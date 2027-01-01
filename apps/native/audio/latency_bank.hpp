// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "latency_compensator.hpp"
#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace fw {

// Bounded, device-independent state for every compensation edge of one
// LatencyAlignment plan. One LatencyCompensator is pre-allocated only
// for edges with a non-zero hard compensation; legal zero-compensation
// edges stay transparent and own no ring. This replaces the "one fixed
// 384008-byte ring per edge, 128 edges worst case ~47 MiB" cost of
// instantiating a compensator per graph edge.
//
// Budgets, checked before any allocation in prepare() (non-realtime):
//   maxNonZeroEdges = maxTotalBytes / LatencyCompensator::storageBytes
//   maxTotalBytes   = 4 MiB, so at most 10 non-zero edges are admitted
// Legal edges are still bounded by LatencyAlignment::maxEdges (128).
// prepare() is transactional: on any failure (invalid plan, budget
// overflow) the previous configuration and all history are untouched.
// A successful prepare() installs fresh compensators, clears old
// history and advances generation(); edge identity is the (from,to)
// pair, never a slot index.
//
// process() is realtime-safe: no allocation, no I/O, O(maxNonZeroEdges)
// lookup. It returns false (and publishes nothing) for unknown edges,
// size mismatches and partially overlapping spans; callers must not
// publish on false. Fully in-place spans are safe.
class LatencyCompensatorBank {
public:
    static constexpr std::size_t maxTotalBytes = 4u * 1024u * 1024u;
    static constexpr std::size_t maxNonZeroEdges =
        maxTotalBytes / LatencyCompensator::storageBytes; // 10
    static_assert(maxNonZeroEdges == 10);

    struct Entry {
        unsigned from = 0, to = 0;
        std::unique_ptr<LatencyCompensator> compensator;
    };

    bool prepare(const LatencyAlignment::Plan& plan) {
        if (!plan.ok()) return false;
        // Capacity pre-check before allocating anything.
        std::size_t nonZero = 0;
        for (const auto& c : plan.compensations()) if (c.frames) ++nonZero;
        if (nonZero > maxNonZeroEdges) return false;
        // Build the replacement state off to the side; commit only on
        // full success, so failures preserve the previous state.
        std::array<std::unique_ptr<LatencyCompensator>, LatencyAlignment::maxEdges> built{};
        std::size_t count = 0;
        for (const auto& c : plan.compensations()) {
            if (!c.frames) continue;
            auto comp = std::make_unique<LatencyCompensator>();
            if (!comp->configure(plan, c.from, c.to)) return false;
            built[count++] = std::move(comp);
        }
        std::vector<Entry> next;
        next.reserve(count);
        std::size_t k = 0;
        for (const auto& c : plan.compensations()) {
            if (!c.frames) continue;
            next.push_back(Entry{c.from, c.to, std::move(built[k++])});
        }
        currentPlan_ = plan;
        entries_ = std::move(next);
        ++generation_;
        return true;
    }

    bool process(unsigned from, unsigned to, std::span<const Frame> input,
                 std::span<Frame> output) noexcept {
        if (!currentPlan_) return false;
        unsigned frames = 0;
        if (currentPlan_->compensationFor(from, to, frames) !=
            LatencyAlignment::Plan::Lookup::legal)
            return false;
        if (frames == 0) { // Legal zero-compensation edge: transparent.
            if (!spansOk(input, output)) return false;
            for (std::size_t i = 0; i < input.size(); ++i) output[i] = input[i];
            return true;
        }
        for (const auto& e : entries_)
            if (e.from == from && e.to == to) return e.compensator->process(input, output);
        return false; // Unreachable after a successful prepare().
    }

    void reset() noexcept {
        for (auto& e : entries_) e.compensator->reset();
    }

    unsigned generation() const noexcept { return generation_; }
    std::size_t nonZeroEdgeCount() const noexcept { return entries_.size(); }
    std::size_t allocatedBytes() const noexcept {
        return entries_.size() * LatencyCompensator::storageBytes;
    }

private:
    static bool spansOk(std::span<const Frame> input, std::span<Frame> output) noexcept {
        if (input.size() != output.size()) return false;
        if (!input.empty() && !output.empty() && input.data() != output.data()) {
            const auto less = std::less<const Frame*>{};
            if (less(input.data(), output.data() + output.size()) &&
                less(output.data(), input.data() + input.size()))
                return false;
        }
        return true;
    }

    std::optional<LatencyAlignment::Plan> currentPlan_;
    std::vector<Entry> entries_;
    unsigned generation_ = 0;
};

} // namespace fw
