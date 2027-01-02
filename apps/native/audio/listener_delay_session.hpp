// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Thin session adapter between per-listener provenance and hard latency
// compensation. It owns exactly two independent listener lanes; each lane
// has its own LatencyCompensatorBank, monotonic epoch and verified allowed
// input mask. There is no device, clock, file, lock, atomic, I/O or
// allocation on process().
//
// A lane's allowed mask is derived only from a trusted ListenerConfig and
// a 5-bit caller mask: openMask & ~excludedMaskFor(listener). Every plan
// edge must also be explicitly attributed to one trusted InputId source
// (never a display name) at configure time. process() accepts an edge only
// when the caller's source matches that edge's binding, so an allowed
// source cannot drive another source's edge or consume its history. An
// excluded source, mismatched/unbound edge, foreign/stale ticket or
// unconfigured lane is refused before the bank is called, so no output is
// published on refusal.
//
// Updating one lane (configure, setOpenMask, beginEpoch) never touches the
// other lane's bank or history. Successful configure/setOpenMask/beginEpoch
// advance that lane's epoch and clear only that lane's bank history; failed
// updates leave its previous state and history untouched.
//
// A raw epoch number is not a ticket: two independent sessions can both
// configure lane 0 at epoch 1, and two lanes of one session can share an
// epoch. Each session therefore owns a process-wide, never-reused owner id
// (saturating allocation; exhaustion fails closed), and currentTicket(slot)
// binds (owner, lane, epoch). process() requires that exact ticket; a
// foreign session's ticket, a stale epoch ticket or another lane's ticket
// is refused before the bank is called, with only scalar comparisons.
#include "latency_bank.hpp"
#include "listener_provenance.hpp"
#include "mixer.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <utility>

namespace fw {

namespace listener_provenance {

// Validate the listener configuration and open mask, then remove the
// listener's fixed exclusions. Invalid listener/config/mask returns no
// value so callers fail closed.
inline std::optional<unsigned> verifiedAllowedMask(const ListenerConfig& config,
                                                   unsigned openMask) noexcept {
    if (!isTrusted(config) || openMask > kInputMask) return std::nullopt;
    const std::optional<unsigned> excluded = excludedMaskFor(config.listener);
    if (!excluded.has_value()) return std::nullopt;
    return openMask & ~*excluded & kInputMask;
}

} // namespace listener_provenance

class ListenerDelaySession {
public:
    static constexpr std::size_t kLaneCount = 2;
    using Epoch = std::uint64_t;

    // Trusted attribution of one independent plan edge to its input source.
    // Identity is the explicit InputId enum, never a display name. Bindings
    // must be unique legal plan edges with a valid source allowed by this
    // lane, and every non-zero compensation edge must be bound. Any legal
    // edge left unbound is refused by process() (fail closed); ambiguous,
    // mismatched or extra bindings reject the whole configure().
    struct EdgeSourceBinding {
        unsigned from = 0;
        unsigned to = 0;
        listener_provenance::InputId source = listener_provenance::InputId::HostMic;
    };

    // Bounded control-side metadata outside the bank's staging budget:
    // both lanes' persistent binding tables, both lane bank objects, one
    // immutable approved plan snapshot per lane (a Plan plus its bounded
    // legal-edge/compensation arrays), and one fixed-size control-side
    // staged native Matrix candidate (the Matrix copy plus the bounded
    // output-alignment staging array used before an atomic commit). The
    // approval wrapper stores the snapshot and the control owner stages the
    // candidate outside the audio path; counting both here keeps the
    // read-only budget honest about the control-side cost rather than only
    // the bank's own staging copy. These are still bounded ring+metadata
    // estimates, not process RSS, allocator slack, code or a timing or
    // real-time claim.
    static constexpr std::size_t bindingsMetadataBytes =
        kLaneCount * LatencyAlignment::maxEdges * sizeof(EdgeSourceBinding);
    static constexpr std::size_t approvedPlanSnapshotBytes =
        sizeof(LatencyAlignment::Plan) +
        LatencyAlignment::maxEdges * (sizeof(LatencyAlignment::Edge) +
                                      sizeof(LatencyAlignment::Compensation));
    static constexpr std::size_t stagedNativeMatrixBytes =
        sizeof(fw::Matrix) + fw::maxOutputs * sizeof(fw::Alignment);
    static_assert(stagedNativeMatrixBytes >= sizeof(fw::Matrix));
    static constexpr std::size_t controlMetadataBytes =
        bindingsMetadataBytes +
        kLaneCount * (sizeof(LatencyCompensatorBank) +
                      approvedPlanSnapshotBytes +
                      sizeof(bool) + sizeof(std::uint64_t)) +
        stagedNativeMatrixBytes;
    static constexpr std::size_t metadataBudgetBytes =
        LatencyCompensatorBank::metadataBudgetBytes + controlMetadataBytes;
    static_assert(controlMetadataBytes > 0);
    static_assert(metadataBudgetBytes > LatencyCompensatorBank::metadataBudgetBytes);
    static_assert(metadataBudgetBytes < std::numeric_limits<std::size_t>::max() / 2);

    // Actual committed per-lane ring usage plus the conservative prepare()
    // metadata bound including the bounded control-side metadata above.
    // These are ring+metadata budgets, not process RSS: allocator slack,
    // code and unrelated objects are excluded. This is diagnostic state
    // only and grants no authorization.
    struct ResourceBudget {
        struct Lane {
            std::size_t nonZeroEdges = 0;
            std::size_t steadyBytes = 0; // Committed ring storage only.
        };
        std::array<Lane, kLaneCount> lanes{};
        std::size_t totalSteadyBytes = 0; // Both lanes' committed rings.
        std::size_t metadataBudgetBytes =
            LatencyCompensatorBank::metadataBudgetBytes + controlMetadataBytes;
        // Single-lane replacement transient peak: both lanes' committed
        // rings (the target lane's old rings are still live while staging)
        // + the candidate lane's rings + the conservative metadata bound.
        // It does not impose or imply a new production capacity limit.
        // Addition saturates at size_t max instead of wrapping, so an
        // out-of-range diagnostic candidate can never report a small peak.
        std::size_t replacementPeakBytes(std::size_t candidateSteadyBytes) const noexcept {
            constexpr std::size_t kMax = std::numeric_limits<std::size_t>::max();
            if (totalSteadyBytes > kMax - metadataBudgetBytes) return kMax;
            const std::size_t base = totalSteadyBytes + metadataBudgetBytes;
            return candidateSteadyBytes > kMax - base ? kMax : base + candidateSteadyBytes;
        }
    };

    enum class ConfigureProblem : std::uint8_t {
        none,
        invalidSlot,
        ownerExhausted,
        invalidPlan,        // Unsupported graph/topology or moved-from plan.
        unsupportedClock,   // Plan badClock/clockMismatch cannot bind this lane.
        invalidConfigMask,
        epochExhausted,
        invalidBindings,
        bankRejected, // Inspect bank.problem for the structured bank reason.
    };

    // Read-only pre-check for configure(). It mirrors the same validation
    // and bank estimate without allocation, history reset, epoch advance or
    // ticket change. ok() still does not guarantee success: allocation or a
    // compensator configure failure inside prepare() can reject afterwards.
    struct ConfigureEstimate {
        ConfigureProblem problem = ConfigureProblem::invalidSlot;
        LatencyCompensatorBank::PlanFit bank{};
        unsigned lane = 0; // Target lane whose replacement was estimated.
        unsigned allowedMask = 0;
        std::size_t laneSteadyBytes = 0;
        std::size_t otherLaneSteadyBytes = 0;
        std::size_t totalSteadyBytes = 0;
        std::size_t replacementPeakBytes = 0;
        std::size_t metadataBudgetBytes =
            LatencyCompensatorBank::metadataBudgetBytes + controlMetadataBytes;
        bool ok() const noexcept { return problem == ConfigureProblem::none; }
    };

    struct Ticket {
        std::uint64_t owner = 0; // Issuing session; 0 = unissued/exhausted.
        unsigned lane = 0;       // Bound listener lane, 0..kLaneCount-1.
        Epoch epoch = 0;         // 0 = never configured.
        bool valid() const noexcept {
            return owner != 0 && epoch != 0 && lane < kLaneCount;
        }
        bool operator==(const Ticket&) const = default;
    };

    // Single-owner state: copying or moving would duplicate the owner id,
    // per-lane epochs, allowed masks and pending delay history (or leave a
    // moved-from object still advertising the old ticket), so clones are
    // refused.
    ListenerDelaySession() noexcept
        : owner_(listener_provenance::detail::nextOwnerId()) {}
    ListenerDelaySession(const ListenerDelaySession&) = delete;
    ListenerDelaySession& operator=(const ListenerDelaySession&) = delete;
    ListenerDelaySession(ListenerDelaySession&&) = delete;
    ListenerDelaySession& operator=(ListenerDelaySession&&) = delete;

    // Actual dual-lane ring/metadata budget snapshot; never changes owner,
    // epoch, bindings, masks or history.
    ResourceBudget resourceBudget() const noexcept {
        ResourceBudget budget;
        for (std::size_t i = 0; i < kLaneCount; ++i) {
            budget.lanes[i].nonZeroEdges = lanes_[i].bank.nonZeroEdgeCount();
            budget.lanes[i].steadyBytes = lanes_[i].bank.allocatedBytes();
            budget.totalSteadyBytes += budget.lanes[i].steadyBytes;
        }
        budget.metadataBudgetBytes = metadataBudgetBytes;
        return budget;
    }

    // Pure read-only estimate of configure() for one lane. It shares the
    // validation order and bank estimate with configure(), but leaves the
    // lane, both banks, epochs, bindings and history untouched.
    ConfigureEstimate estimateConfigure(
        unsigned slot, const listener_provenance::ListenerConfig& config,
        unsigned openMask, const LatencyAlignment::Plan& plan,
        std::span<const EdgeSourceBinding> edgeSources) const noexcept {
        return evaluateConfigure(slot, config, openMask, plan, edgeSources);
    }

    // Install or replace one listener lane. Rejections (bad lane/config/
    // mask/plan/bindings, epoch exhaustion, bank budget/allocation failure)
    // leave the lane's prior configuration, bindings, epoch and history
    // untouched. On success the lane's bank receives the plan (clearing only
    // its history) and the lane epoch advances.
    bool configure(unsigned slot, const listener_provenance::ListenerConfig& config,
                   unsigned openMask, const LatencyAlignment::Plan& plan,
                   std::span<const EdgeSourceBinding> edgeSources) {
        const ConfigureEstimate estimate =
            evaluateConfigure(slot, config, openMask, plan, edgeSources);
        if (!estimate.ok()) return false;
        Lane* lane = laneFor(slot);
        if (!lane->bank.prepare(plan)) return false; // Transactional in the bank.
        lane->bindingCount = edgeSources.size();
        for (std::size_t i = 0; i < edgeSources.size(); ++i)
            lane->bindings[i] = edgeSources[i];
        lane->configured = true;
        lane->config = config;
        lane->openMask = openMask;
        lane->allowedMask = estimate.allowedMask;
        ++lane->epoch;
        return true;
    }

    // Change one configured lane's caller open mask while keeping its
    // plan/delay. A real mask change clears only this lane's bank history
    // and advances its epoch; the other lane is untouched. An unchanged
    // mask is accepted as a no-op without clearing history.
    bool setOpenMask(unsigned slot, unsigned openMask) {
        Lane* lane = laneFor(slot);
        if (!lane || !lane->configured || owner_ == 0) return false;
        if (openMask == lane->openMask) return true;
        const auto allowed = listener_provenance::verifiedAllowedMask(lane->config, openMask);
        if (!allowed.has_value()) return false;
        if (lane->epoch == std::numeric_limits<Epoch>::max()) return false; // Fail closed.
        lane->openMask = openMask;
        lane->allowedMask = *allowed;
        lane->bank.reset();
        ++lane->epoch;
        return true;
    }

    // Start a new epoch for one configured lane without changing its
    // plan or masks: clears only this lane's bank history and invalidates
    // its previous epoch. The other lane is untouched.
    bool beginEpoch(unsigned slot) {
        Lane* lane = laneFor(slot);
        if (!lane || !lane->configured || owner_ == 0) return false;
        if (lane->epoch == std::numeric_limits<Epoch>::max()) return false; // Fail closed.
        lane->bank.reset();
        ++lane->epoch;
        return true;
    }

    // Process one edge of this listener's plan. The call is accepted only
    // for a configured lane, its current (owner, lane, epoch) ticket, a
    // source bit present in the verified allowed mask, and an edge
    // explicitly bound to that same source. A foreign session ticket, stale
    // ticket or ticket for the other lane is refused before the bank is
    // called. Only scalar comparisons run here; no lock or allocation.
    // Refusals publish nothing.
    bool process(unsigned slot, const Ticket& expectedTicket,
                 listener_provenance::InputId source, unsigned from, unsigned to,
                 std::span<const Frame> input, std::span<Frame> output) noexcept {
        Lane* lane = laneFor(slot);
        if (!lane || !lane->configured) return false;
        if (!expectedTicket.valid() || expectedTicket.owner != owner_ ||
            expectedTicket.lane != slot || expectedTicket.epoch != lane->epoch)
            return false;
        if (!sourceAllowed(*lane, source)) return false; // Excluded or unknown source.
        if (!edgeBoundToSource(*lane, from, to, source)) return false; // Mismatched/unbound edge.
        return lane->bank.process(lane->bank.currentTicket(), from, to, input, output);
    }

    bool configured(unsigned slot) const noexcept {
        const Lane* lane = laneFor(slot);
        return lane && lane->configured;
    }
    // Diagnostic epoch value only; process() accepts only currentTicket().
    Epoch epoch(unsigned slot) const noexcept {
        const Lane* lane = laneFor(slot);
        return lane ? lane->epoch : 0;
    }
    // Owner-bound ticket for the current lane generation. An unconfigured
    // lane, exhausted owner id or out-of-range slot returns an invalid
    // default ticket that process() refuses.
    Ticket currentTicket(unsigned slot) const noexcept {
        const Lane* lane = laneFor(slot);
        if (!lane || !lane->configured || owner_ == 0 || lane->epoch == 0) return Ticket{};
        return Ticket{owner_, slot, lane->epoch};
    }
    unsigned openMask(unsigned slot) const noexcept {
        const Lane* lane = laneFor(slot);
        return lane ? lane->openMask : 0;
    }
    unsigned allowedMask(unsigned slot) const noexcept {
        const Lane* lane = laneFor(slot);
        return lane ? lane->allowedMask : 0;
    }

private:
    struct Lane {
        bool configured = false;
        listener_provenance::ListenerConfig config{};
        unsigned openMask = 0;
        unsigned allowedMask = 0;
        Epoch epoch = 0;
        std::array<EdgeSourceBinding, LatencyAlignment::maxEdges> bindings{};
        std::size_t bindingCount = 0;
        LatencyCompensatorBank bank;
    };

    ConfigureEstimate evaluateConfigure(
        unsigned slot, const listener_provenance::ListenerConfig& config,
        unsigned openMask, const LatencyAlignment::Plan& plan,
        std::span<const EdgeSourceBinding> edgeSources) const noexcept {
        ConfigureEstimate estimate;
        estimate.lane = slot;
        const Lane* lane = laneFor(slot);
        const ResourceBudget budget = resourceBudget();
        estimate.totalSteadyBytes = budget.totalSteadyBytes;
        estimate.metadataBudgetBytes = budget.metadataBudgetBytes;
        if (!lane) {
            estimate.problem = ConfigureProblem::invalidSlot;
            return estimate;
        }
        estimate.laneSteadyBytes = budget.lanes[slot].steadyBytes;
        estimate.otherLaneSteadyBytes =
            budget.totalSteadyBytes - estimate.laneSteadyBytes;
        estimate.bank = lane->bank.estimatePlan(plan);
        estimate.replacementPeakBytes =
            budget.replacementPeakBytes(estimate.bank.nextSteadyBytes);
        if (owner_ == 0) {
            estimate.problem = ConfigureProblem::ownerExhausted;
            return estimate;
        }
        if (!plan.ok()) {
            const auto planProblem = plan.problem();
            estimate.problem =
                (planProblem == LatencyAlignment::Problem::badClock ||
                 planProblem == LatencyAlignment::Problem::clockMismatch)
                    ? ConfigureProblem::unsupportedClock
                    : ConfigureProblem::invalidPlan;
            return estimate;
        }
        const auto allowed = listener_provenance::verifiedAllowedMask(config, openMask);
        if (!allowed.has_value()) {
            estimate.problem = ConfigureProblem::invalidConfigMask;
            return estimate;
        }
        estimate.allowedMask = *allowed;
        if (lane->epoch == std::numeric_limits<Epoch>::max()) {
            estimate.problem = ConfigureProblem::epochExhausted;
            return estimate;
        }
        if (!validBindings(plan, *allowed, edgeSources)) {
            estimate.problem = ConfigureProblem::invalidBindings;
            return estimate;
        }
        if (!estimate.bank.ok()) {
            estimate.problem = ConfigureProblem::bankRejected;
            return estimate;
        }
        estimate.problem = ConfigureProblem::none;
        return estimate;
    }

    static bool validBindings(const LatencyAlignment::Plan& plan, unsigned allowedMask,
                              std::span<const EdgeSourceBinding> bindings) noexcept {
        if (bindings.size() > LatencyAlignment::maxEdges) return false;
        // Index the bounded binding set once: validate each item, sort by
        // edge identity, reject adjacent duplicates and binary-search the
        // plan's stateful edges. No allocation runs here (control side).
        struct EdgeKey {
            unsigned from = 0;
            unsigned to = 0;
        };
        const auto less = [](const EdgeKey& a, const EdgeKey& b) noexcept {
            return a.from != b.from ? a.from < b.from : a.to < b.to;
        };
        std::array<EdgeKey, LatencyAlignment::maxEdges> indexed{};
        const std::size_t count = bindings.size();
        for (std::size_t i = 0; i < count; ++i) {
            const auto& b = bindings[i];
            const unsigned raw = static_cast<unsigned>(b.source);
            if (raw >= listener_provenance::kInputCount) return false;
            if ((allowedMask & (1u << raw)) == 0) return false; // Excluded source attribution.
            if (!plan.hasLegalEdge(b.from, b.to)) return false;
            indexed[i] = EdgeKey{b.from, b.to};
        }
        const std::span<EdgeKey> sorted(indexed.data(), count);
        std::sort(sorted.begin(), sorted.end(), less);
        for (std::size_t i = 1; i < count; ++i)
            if (sorted[i].from == sorted[i - 1].from && sorted[i].to == sorted[i - 1].to)
                return false; // Duplicate/ambiguous edge attribution.
        // Every stateful edge must be explicitly attributed before install.
        for (const auto& c : plan.compensations()) {
            const auto it = std::lower_bound(sorted.begin(), sorted.end(),
                                             EdgeKey{c.from, c.to}, less);
            if (it == sorted.end() || it->from != c.from || it->to != c.to)
                return false;
        }
        return true;
    }

    static bool edgeBoundToSource(const Lane& lane, unsigned from, unsigned to,
                                  listener_provenance::InputId source) noexcept {
        for (std::size_t i = 0; i < lane.bindingCount; ++i)
            if (lane.bindings[i].from == from && lane.bindings[i].to == to)
                return lane.bindings[i].source == source;
        return false;
    }

    Lane* laneFor(unsigned slot) noexcept {
        return slot < kLaneCount ? &lanes_[slot] : nullptr;
    }
    const Lane* laneFor(unsigned slot) const noexcept {
        return slot < kLaneCount ? &lanes_[slot] : nullptr;
    }

    static bool sourceAllowed(const Lane& lane, listener_provenance::InputId source) noexcept {
        const unsigned raw = static_cast<unsigned>(source);
        if (raw >= listener_provenance::kInputCount) return false;
        return (lane.allowedMask & (1u << raw)) != 0;
    }

    std::uint64_t owner_ = 0; // Assigned once; never reused; 0 = exhausted.
    std::array<Lane, kLaneCount> lanes_{};
};

} // namespace fw
