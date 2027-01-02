// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "latency_compensator.hpp"
#include "listener_provenance.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <type_traits>
#include <memory>
#include <new>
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
// Budgets, checked before any allocation in prepare() (non-realtime,
// quiesced control thread only; prepare() is not thread-safe and must
// not run while process() is active):
//   steadyBudgetBytes = 4 MiB of committed ring storage only, so at
//     most maxNonZeroEdges = 4 MiB / 384008 = 10 non-zero edges.
//   maxPeakBytes      = 2 * steadyBudgetBytes + metadataBudgetBytes,
//     covering the worst case of the old committed state plus a full
//     replacement staging build during one prepare() (~7.3 MiB of
//     rings). These are ring-plus-metadata budgets, not process RSS:
//     allocator slack, code and unrelated objects are excluded.
// Legal edges are still bounded by LatencyAlignment::maxEdges (128).
// prepare() is transactional: the replacement Plan and entries are
// built completely in locals, resource failures (bad_alloc) are caught
// and reported as false, and only then is state committed with
// noexcept moves. Any failure leaves the previous configuration and
// all history untouched. A successful prepare() installs fresh
// compensators, clears old history and advances generation(); edge
// identity is the (from,to) pair, never a slot index. Generation
// never wraps: at the unsigned maximum prepare() fails closed.
// reset() clears history only; it changes neither plan nor generation,
// so the current ticket stays valid across reset().
//
// A generation scalar alone is not a ticket: two independent banks can
// both prepare at generation 1. Each bank therefore owns a process-wide,
// never-reused owner id (saturating allocation; exhaustion fails closed)
// assigned once at construction, and currentTicket() binds (owner,
// generation). process() requires that exact ticket; a foreign bank's
// ticket, a stale generation ticket or an invalid ticket is refused with
// scalar-only checks before any stateful lookup. Copying or moving would
// duplicate the owner id and pending delay history (or leave a moved-from
// object still advertising the old ticket), so the bank is single-owner
// and cannot be cloned or moved.
//
// process() is realtime-safe: no lock, allocation or I/O, O(maxNonZeroEdges)
// lookup. It returns false (and publishes nothing) for foreign/stale
// tickets, unknown edges, size mismatches and partially overlapping spans;
// callers must not publish on false. Fully in-place spans are safe; a legal
// zero-compensation edge returns immediately for in-place or empty spans
// without copying or writing.
class LatencyCompensatorBank {
public:
    struct Entry {
        unsigned from = 0, to = 0;
        std::unique_ptr<LatencyCompensator> compensator;
    };

    struct Ticket {
        std::uint64_t owner = 0; // Issuing bank; 0 = unissued/exhausted.
        unsigned generation = 0; // 0 = never successfully prepared.
        bool valid() const noexcept { return owner != 0 && generation != 0; }
        bool operator==(const Ticket&) const = default;
    };

    static constexpr std::size_t steadyBudgetBytes = 4u * 1024u * 1024u;
    static constexpr std::size_t maxTotalBytes = steadyBudgetBytes; // Steady ring budget.
    static constexpr std::size_t maxNonZeroEdges =
        steadyBudgetBytes / LatencyCompensator::storageBytes; // 10
    static_assert(maxNonZeroEdges == 10);
    // Conservative metadata upper bound for a prepare(): full
    // sizeof(LatencyCompensator) objects for BOTH the old committed
    // state and the new staging build, plus old and new Plan copies
    // (legal-edge and compensation vectors), both entries vectors and
    // the staging unique_ptr array. Rings are therefore counted twice
    // (once in the steady/peak ring budgets, once inside the full
    // object sizeof) on purpose. This is a budget bound, not RSS.
    static constexpr std::size_t metadataBudgetBytes =
        2 * maxNonZeroEdges * sizeof(LatencyCompensator) +
        2 * LatencyAlignment::maxEdges * (sizeof(LatencyAlignment::Edge) +
                                          sizeof(LatencyAlignment::Compensation)) +
        2 * maxNonZeroEdges * sizeof(Entry) +
        LatencyAlignment::maxEdges * sizeof(std::unique_ptr<LatencyCompensator>) + 128;
    static constexpr std::size_t maxPeakBytes =
        2 * steadyBudgetBytes + metadataBudgetBytes;

    enum class FitProblem : std::uint8_t {
        none,
        invalidPlan,
        ownerExhausted,
        generationExhausted,
        nonzeroEdgesExceeded,
        peakBudgetExceeded,
    };

    // Structured result of the allocation-free pre-check shared with
    // prepare(). peakBytes counts the committed rings, the replacement
    // rings staged by prepare() and the conservative metadata budget; it is
    // not process RSS. ok() means those resource and state checks pass, not
    // that prepare() is guaranteed to succeed: allocation, compensator
    // configuration or a raced test fault can still reject without changing
    // the bank.
    struct PlanFit {
        FitProblem problem = FitProblem::invalidPlan;
        std::size_t currentSteadyBytes = 0; // Committed rings before prepare().
        std::size_t nextNonZeroEdges = 0;
        std::size_t nextSteadyBytes = 0;    // Replacement rings staged by prepare().
        std::size_t peakBytes = 0;          // current + next + metadata budget.
        bool ok() const noexcept { return problem == FitProblem::none; }
    };

    using Generation = unsigned;

    LatencyCompensatorBank() noexcept
        : owner_(listener_provenance::detail::nextOwnerId()) {}
    LatencyCompensatorBank(const LatencyCompensatorBank&) = delete;
    LatencyCompensatorBank& operator=(const LatencyCompensatorBank&) = delete;
    LatencyCompensatorBank(LatencyCompensatorBank&&) = delete;
    LatencyCompensatorBank& operator=(LatencyCompensatorBank&&) = delete;

    // Test seam (instance state, not a process-wide global): arm a
    // single deterministic bad_alloc in this instance's next
    // prepare() after `after` new entries have been allocated.
    // Quiesced control thread only; default disarmed.
    void armAllocationFailureAfterEntriesForTests(unsigned after) noexcept {
        allocationFaultAfterEntries_ = after;
    }

    // Read-only, bounded and allocation-free resource/state estimate. It
    // never reads or clears bank history, never changes the ticket or
    // generation and shares evaluatePlan() with prepare() so the pre-check
    // cannot drift.
    PlanFit estimatePlan(const LatencyAlignment::Plan& plan) const noexcept {
        return evaluatePlan(plan);
    }

    bool prepare(const LatencyAlignment::Plan& plan) {
        const PlanFit fit = evaluatePlan(plan);
        if (!fit.ok()) return false;
        const std::size_t nonZero = fit.nextNonZeroEdges;
        // Build the complete replacement in locals. Resource failures
        // return false without touching committed state.
        std::optional<LatencyAlignment::Plan> nextPlan;
        std::vector<Entry> next;
        try {
            nextPlan.emplace(plan);
            next.reserve(nonZero);
            std::size_t builtCount = 0;
            for (const auto& c : plan.compensations()) {
                if (!c.frames) continue;
                auto comp = std::make_unique<LatencyCompensator>();
                if (!comp->configure(plan, c.from, c.to)) return false;
                next.push_back(Entry{c.from, c.to, std::move(comp)});
                if (++builtCount == allocationFaultAfterEntries_) {
                    allocationFaultAfterEntries_ = std::numeric_limits<unsigned>::max();
                    throw std::bad_alloc{};
                }
            }
        } catch (const std::bad_alloc&) {
            return false;
        } catch (...) {
            return false;
        }
        // Commit: noexcept moves only (asserted below).
        currentPlan_ = std::move(nextPlan);
        entries_ = std::move(next);
        ++generation_;
        return true;
    }

    // The only public processing entry. The caller must present this
    // bank's current owner-bound ticket, as issued by the prepare() it
    // intends to run against; a foreign bank's ticket, a stale generation
    // or an invalid ticket is rejected even for a known edge.
    bool process(const Ticket& expectedTicket, unsigned from, unsigned to,
                 std::span<const Frame> input, std::span<Frame> output) noexcept {
        if (!currentPlan_ || !expectedTicket.valid() ||
            expectedTicket.owner != owner_ ||
            expectedTicket.generation != generation_) return false;
        return processUnchecked(from, to, input, output);
    }

private:
    bool processUnchecked(unsigned from, unsigned to, std::span<const Frame> input,
                          std::span<Frame> output) noexcept {
        if (!currentPlan_) return false;
        unsigned frames = 0;
        if (currentPlan_->compensationFor(from, to, frames) !=
            LatencyAlignment::Plan::Lookup::legal)
            return false;
        if (frames == 0) { // Legal zero-compensation edge: transparent.
            if (!spansOk(input, output)) return false;
            // Identical in-place spans already hold the result and empty
            // spans have nothing to copy: both are true zero-copy paths with
            // no stores. Only distinct non-overlapping spans need a copy.
            if (input.empty() || input.data() == output.data()) return true;
            for (std::size_t i = 0; i < input.size(); ++i) output[i] = input[i];
            return true;
        }
        for (const auto& e : entries_)
            if (e.from == from && e.to == to) return e.compensator->process(input, output);
        return false; // Unreachable after a successful prepare().
    }

public:
    void reset() noexcept {
        for (auto& e : entries_) e.compensator->reset();
    }

    // Diagnostic generation value only; process() accepts only
    // currentTicket(). Successful prepare() advances it; reset() does not.
    Generation generation() const noexcept { return generation_; }
    // Owner-bound ticket for the current successful prepare(). Unprepared,
    // exhausted or out-of-range state yields an invalid default ticket that
    // process() refuses.
    Ticket currentTicket() const noexcept {
        if (!currentPlan_ || owner_ == 0 || generation_ == 0) return Ticket{};
        return Ticket{owner_, generation_};
    }
    std::size_t nonZeroEdgeCount() const noexcept { return entries_.size(); }
    std::size_t allocatedBytes() const noexcept {
        return entries_.size() * LatencyCompensator::storageBytes;
    }

private:
    PlanFit evaluatePlan(const LatencyAlignment::Plan& plan) const noexcept {
        PlanFit fit;
        fit.currentSteadyBytes = allocatedBytes();
        if (!plan.ok()) return fit; // invalidPlan
        for (const auto& c : plan.compensations())
            if (c.frames) ++fit.nextNonZeroEdges;
        fit.nextSteadyBytes = fit.nextNonZeroEdges * LatencyCompensator::storageBytes;
        fit.peakBytes =
            fit.currentSteadyBytes + fit.nextSteadyBytes + metadataBudgetBytes;
        if (owner_ == 0) fit.problem = FitProblem::ownerExhausted;
        else if (generation_ == std::numeric_limits<Generation>::max())
            fit.problem = FitProblem::generationExhausted;
        else if (fit.nextNonZeroEdges > maxNonZeroEdges)
            fit.problem = FitProblem::nonzeroEdgesExceeded;
        else if (fit.peakBytes > maxPeakBytes)
            fit.problem = FitProblem::peakBudgetExceeded;
        else fit.problem = FitProblem::none;
        return fit;
    }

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

    static_assert(std::is_nothrow_move_assignable_v<std::optional<LatencyAlignment::Plan>>);
    static_assert(std::is_nothrow_move_assignable_v<std::vector<Entry>>);
    static_assert(std::is_nothrow_move_constructible_v<LatencyCompensator>);

    std::uint64_t owner_ = 0; // Assigned once; never reused; 0 = exhausted.
    std::optional<LatencyAlignment::Plan> currentPlan_;
    std::vector<Entry> entries_;
    Generation generation_ = 0;
    unsigned allocationFaultAfterEntries_ = std::numeric_limits<unsigned>::max();
};

} // namespace fw
