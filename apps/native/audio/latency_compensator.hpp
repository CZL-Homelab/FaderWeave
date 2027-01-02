// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "effects.hpp"
#include "latency_alignment.hpp"
#include <array>
#include <cstddef>
#include <functional>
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
// instance per compensation edge, regardless of the configured delay.
// reset() invalidates history with two scalar stores (cursor and valid
// frame count) instead of writing all 2 * 48001 floats (384008 bytes);
// stale slots are never read before a full delay of new input has been
// written. A full 128-edge graph would therefore cost up to ~47 MiB if
// every edge got its own instance, so a full-graph allocation strategy
// is deliberately not implemented here yet.
class LatencyCompensator {
public:
    static constexpr unsigned maxDelayFrames = LatencyAlignment::maxProcessingLatency;
    static constexpr std::size_t subChannels = 2; // Frame::l, Frame::r
    static constexpr std::size_t ringCapacity = maxDelayFrames + 1;
    static constexpr std::size_t storageBytes = subChannels * ringCapacity * sizeof(float);
    static_assert(storageBytes == 384008);

    // Build (or rebuild) the delay from a compute()-produced plan for one
    // legal edge. Plan state is private and only compute() constructs it,
    // so this is a single compensationFor() lookup: a legal edge with no
    // entry means zero delay, an unknown edge or an invalid plan rejects.
    // Returns false and preserves the previous configuration and history
    // on rejection.
    bool configure(const LatencyAlignment::Plan& plan, unsigned from, unsigned to) noexcept {
        unsigned frames = 0;
        if (plan.compensationFor(from, to, frames) != LatencyAlignment::Plan::Lookup::legal)
            return false;
        if (frames > maxDelayFrames) return false;
        delay_ = frames;
        configured_ = true;
        reset();
        return true;
    }

    // Clear history only; the configured delay is preserved. No ring slot
    // is read until delay fresh frames have been written after this reset.
    void reset() noexcept {
        write_ = 0;
        validFrames_ = 0;
    }

    // Delay one block. No allocation, no I/O. Returns true only when
    // the output was fully published; callers must not publish on false.
    // Unconfigured state, size mismatch and partially overlapping spans
    // return false and leave the output untouched. A fully identical
    // in-place span is safe: each input frame is read into locals before
    // its output slot is written.
    bool process(std::span<const Frame> input, std::span<Frame> output) noexcept {
        if (!configured_ || input.size() != output.size()) return false;
        // Partial overlap is rejected. Pointer ranges from unrelated
        // arrays have no defined relational order, so compare with
        // std::less (a strict total order). Identical spans (same
        // address, equal size) are the only overlap allowed: in-place.
        if (!input.empty() && !output.empty() && input.data() != output.data()) {
            const auto less = std::less<const Frame*>{};
            const auto inEnd = input.data() + input.size();
            const auto outEnd = output.data() + output.size();
            if (less(input.data(), outEnd) && less(output.data(), inEnd)) return false;
        }
        if (delay_ == 0) { // Transparent: never touch the rings.
            for (std::size_t i = 0; i < input.size(); ++i) output[i] = input[i];
            return true;
        }
        const unsigned delay = delay_;
        // Source slot for the first frame is (write_ + capacity - delay) mod
        // capacity; since delay <= maxDelayFrames < capacity that is one
        // conditional subtract. Both cursors then advance by one per frame
        // with a single conditional wrap, so the inner loop has no modulo or
        // division. The read cursor also advances during warm-up (unused) so
        // it is aligned as soon as validFrames_ reaches delay.
        std::size_t read = write_ >= delay ? write_ - delay
                                           : write_ + ringCapacity - delay;
        for (std::size_t i = 0; i < input.size(); ++i) {
            const float in[2] = {input[i].l, input[i].r};
            float out[2] = {0.0f, 0.0f};
            if (validFrames_ >= delay)
                for (std::size_t ch = 0; ch < subChannels; ++ch)
                    out[ch] = rings_[ch][read];
            for (std::size_t ch = 0; ch < subChannels; ++ch)
                rings_[ch][write_] = in[ch];
            output[i] = Frame{out[0], out[1]};
            if (++write_ == ringCapacity) write_ = 0;
            if (++read == ringCapacity) read = 0;
            if (validFrames_ < delay) ++validFrames_;
        }
        return true;
    }

    unsigned delayFrames() const noexcept { return delay_; }
    bool configured() const noexcept { return configured_; }
private:
    std::array<std::array<float, ringCapacity>, subChannels> rings_{};
    std::size_t write_ = 0;
    unsigned delay_ = 0;
    unsigned validFrames_ = 0; // Fresh frames written since reset, capped at delay_.
    bool configured_ = false;
};

} // namespace fw
