// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Device-free control-side R&D adapter between fw::listener_provenance's
// per-listener typed clock owner and fw::ObservedListenerDelaySession's
// matrix-observed lane owner. It is header-only, never linked into a host,
// library or production bank, opens no device/thread/timer/file/network,
// and never mutates a native Matrix unless an explicit approved edge
// projection succeeds.
//
// One scope owns exactly one trusted ListenerClock and references one
// observed-session lane. configure() always takes its trusted ListenerConfig
// from that clock, so a caller cannot configure one listener role under
// another clock identity. process() requires both the scope's current clock
// ticket (owner + generation) and its current observed lane ticket (owner +
// lane + epoch) to match exactly before forwarding; a foreign same-generation
// clock owner, a foreign session owner, cross-lane ticket, stale clock/lane
// generation or reset generation is refused without calling the peer lane
// or publishing output. configureApproved() additionally binds one immutable
// approved LatencyAlignment plan snapshot to a never-reused plan owner and
// issues a lane receipt; compensation and planned processing use only that
// receipt and its stored plan, never caller-supplied delay values.
//
// Native projection remains an explicit, narrow handoff: it checks the
// current receipt (owner/plan/lane/listener), the approved legal edge and
// the native maxSyncFrames bound before replacing active matrix output
// alignments. The single-output form updates one output; the staged batch
// form validates every distinct target first, builds one fixed-size local
// Matrix candidate from the caller's current Matrix without allocation, and
// commits all targets with one assignment. Any stale, foreign, tampered,
// invalid, duplicate or conflicting target leaves the original Matrix
// untouched, so the previous native configuration stays authoritative.
//
// A receipt authorizes one approved plan snapshot; it is not a snapshot of
// the Matrix. Projection is a single synchronous control-owner call: the
// caller's current Matrix is sampled once, external legal updates to
// non-target fields/outputs are preserved, and callers must supply targets
// derived from that current Matrix rather than a cached prior projection.
// Concurrent Matrix writers are outside this contract.
#include "mixer.hpp"
#include "observed_listener_delay_session.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

namespace fw::listener_rnd {

class ListenerPlanScope {
public:
    using Clock = listener_provenance::ListenerClock;
    using ClockTicket = Clock::Ticket;
    using LaneTicket = ObservedListenerDelaySession::Ticket;
    using ControlVersion = ObservedListenerDelaySession::ControlVersion;
    using EdgeSourceBinding = ObservedListenerDelaySession::EdgeSourceBinding;

    // Explicit native target for one approved plan edge. Distinct outputs
    // are required within one staged batch; storage is caller-owned and is
    // checked only for non-zero delays. The descriptor is plain fixed data so
    // a batch span never allocates and could be copied as plain bytes.
    struct NativeAlignmentTarget {
        unsigned output = 0;
        unsigned from = 0;
        unsigned to = 0;
        fw::SyncBank* storage = nullptr;
    };
    static constexpr std::size_t maxNativeTargets = fw::maxOutputs;
    static constexpr std::size_t stagedMatrixBytes = sizeof(fw::Matrix);
    static constexpr std::size_t stagedProjectionBytes =
        stagedMatrixBytes + maxNativeTargets * sizeof(fw::Alignment);
    static_assert(stagedProjectionBytes ==
                  ListenerDelaySession::stagedNativeMatrixBytes);

    // Receipt for one accepted approved-plan installation on this lane. The
    // plan owner is a process-wide never-reused id, so equal numeric clock
    // or lane generations from another lane/plan can never be substituted.
    struct PlanReceipt {
        std::uint64_t planOwner = 0;
        ClockTicket clock{};
        LaneTicket lane{};
        unsigned listener = 0;
        bool valid() const noexcept {
            return planOwner != 0 && clock.valid() && lane.valid() &&
                   listener >= 1 && listener <= 4;
        }
        bool operator==(const PlanReceipt&) const = default;
    };

    ListenerPlanScope(unsigned listener,
                      ObservedListenerDelaySession& session,
                      unsigned slot) noexcept
        : clock_(listener, true, true), session_(session), slot_(slot) {}
    ListenerPlanScope(const ListenerPlanScope&) = delete;
    ListenerPlanScope& operator=(const ListenerPlanScope&) = delete;
    ListenerPlanScope(ListenerPlanScope&&) = delete;
    ListenerPlanScope& operator=(ListenerPlanScope&&) = delete;

    // Start a new clock generation. If the referenced lane is currently
    // configured, advance/reset that lane too so both paired tickets change
    // together; the old pair is refused from then on.
    bool beginClock() {
        clockTicket_ = clock_.begin();
        laneTicket_ = LaneTicket{};
        plan_.reset();
        planOwner_ = 0;
        if (!clockTicket_.valid()) return false;
        if (session_.configured(slot_)) {
            if (!session_.beginEpoch(slot_)) return false;
            laneTicket_ = session_.currentTicket(slot_);
        }
        return true;
    }

    // Install or replace the referenced lane using only this clock's
    // trusted listener role and the observed Matrix snapshot. Any
    // rejection clears the scoped plan receipt and lane ticket; a valid
    // clock authority still forwards the rejected command to the observed
    // adapter so its version is consumed and the target lane fails closed
    // without touching the peer lane.
    bool configure(ControlVersion controlVersion, const fw::Matrix& matrix,
                   const LatencyAlignment::Plan& plan,
                   std::span<const EdgeSourceBinding> bindings) {
        plan_.reset();
        planOwner_ = 0;
        laneTicket_ = LaneTicket{};
        if (!clockTicket_.valid() || !clockTicket_.owner ||
            !clock_.trusted() ||
            clockTicket_.generation != clock_.generation()) {
            return false;
        }
        if (!session_.configure(slot_, controlVersion, matrix, clock_.config(),
                                plan, bindings)) {
            laneTicket_ = LaneTicket{};
            return false;
        }
        laneTicket_ = session_.currentTicket(slot_);
        if (!laneTicket_.valid() || laneTicket_.lane != slot_) {
            laneTicket_ = LaneTicket{};
            return false;
        }
        return true;
    }

    // Install an approved immutable plan snapshot only after the same
    // read-only estimate succeeds. On any rejection the scoped receipt is
    // cleared and the observed adapter applies its normal fail-closed lane
    // invalidation; an accepted install issues a fresh receipt binding the
    // plan owner to this exact clock/lane generation pair.
    bool configureApproved(ControlVersion controlVersion, const fw::Matrix& matrix,
                           const LatencyAlignment::Plan& plan,
                           std::span<const EdgeSourceBinding> bindings) {
        plan_.reset();
        planOwner_ = 0;
        laneTicket_ = LaneTicket{};
        const bool clockOk = clockTicket_.valid() && clock_.trusted() &&
            clockTicket_.owner != 0 &&
            clockTicket_.generation == clock_.generation();
        if (!clockOk) return false;
        if (!plan.ok()) {
            // An invalid or moved-from plan is still a new command: consume
            // its version and fail the target lane closed instead of leaving
            // the previously approved plan receipt publishable.
            invalidate(controlVersion, matrix, bindings);
            return false;
        }
        const auto planOwner = listener_provenance::detail::nextOwnerId();
        if (planOwner == 0) {
            // Never install an approved lane without a fresh owner receipt.
            // Consume the command with a rejected plan so the observed
            // adapter still invalidates only the target lane.
            invalidate(controlVersion, matrix, bindings);
            return false;
        }
        // Take the independent immutable snapshot before the session commit.
        // The local copy is the only fallible step outside the bank; the
        // optional move below is noexcept. If this allocation fails, the
        // command still consumes its version and fails only the target lane.
        std::optional<LatencyAlignment::Plan> approved;
        try {
            approved.emplace(plan);
        } catch (...) {
            invalidate(controlVersion, matrix, bindings);
            return false;
        }
        const auto estimate = session_.estimateConfigure(
            slot_, controlVersion, matrix, clock_.config(), plan, bindings);
        const bool estimateOk = estimate.ok();
        const bool installed = session_.configure(
            slot_, controlVersion, matrix, clock_.config(), plan, bindings);
        if (!estimateOk || !installed) {
            return false;
        }
        laneTicket_ = session_.currentTicket(slot_);
        if (!laneTicket_.valid() || laneTicket_.lane != slot_) {
            laneTicket_ = LaneTicket{};
            return false;
        }
        static_assert(std::is_nothrow_move_constructible_v<LatencyAlignment::Plan>);
        plan_.emplace(std::move(*approved)); // No allocation after commit.
        planOwner_ = planOwner;
        return true;
    }

    // Project one legal edge of the currently approved plan into a native
    // Mixer Matrix output alignment. The caller supplies the explicit
    // output/edge mapping; the receipt binds this scope's owner, clock,
    // lane and plan. Any stale/foreign/tampered receipt, illegal edge,
    // inactive output, missing storage or delay beyond the native
    // maxSyncFrames bound leaves the Matrix untouched so the previous native
    // configuration and history remain authoritative. A successful
    // projection marks only that output for a fresh native alignment history.
    bool projectNativeAlignment(fw::Matrix& matrix, const PlanReceipt& receipt,
                                unsigned output, unsigned from, unsigned to,
                                fw::SyncBank* storage) const noexcept {
        if (matrix.outputs > fw::maxOutputs) return false;
        if (output >= fw::maxOutputs || output >= matrix.outputs) return false;
        const PlanReceipt current = planReceipt();
        if (!current.valid() || receipt != current) return false;
        if (plan_->clock().sampleRate != fw::rate) return false;
        unsigned frames = 0;
        if (plan_->compensationFor(from, to, frames) !=
            LatencyAlignment::Plan::Lookup::legal)
            return false;
        if (frames > fw::maxSyncFrames) return false;
        if (frames != 0 && storage == nullptr) return false;
        matrix.alignment[output] = fw::Alignment{frames, frames ? storage : nullptr, true};
        return true;
    }

    // Transactional multi-output form for one approved plan and receipt.
    // Every target maps a distinct active output to a legal plan edge within
    // maxSyncFrames with storage present for a non-zero delay. Duplicate or
    // conflicting targets for the same output reject the whole batch. After
    // all targets validate, one local fixed-size Matrix candidate is copied
    // from the caller's current Matrix and updated, then assigned once to the
    // caller's Matrix; validation and the commit never allocate. This is
    // control-thread staging only, not an audio-thread guarantee and not
    // production wiring. Any rejection leaves the original Matrix, previous
    // native alignment and history untouched. Legal updates already present
    // in the current Matrix outside the explicit target outputs are carried
    // into the candidate unchanged; no earlier staged copy is cached here.
    bool projectNativeAlignments(
        fw::Matrix& matrix, const PlanReceipt& receipt,
        std::span<const NativeAlignmentTarget> targets) const noexcept {
        if (targets.empty() || targets.size() > maxNativeTargets) return false;
        if (matrix.outputs > fw::maxOutputs) return false;
        const PlanReceipt current = planReceipt();
        if (!current.valid() || receipt != current) return false;
        if (plan_->clock().sampleRate != fw::rate) return false;
        std::array<fw::Alignment, fw::maxOutputs> accepted{};
        std::array<bool, fw::maxOutputs> seen{};
        bool changed = false;
        for (const auto& target : targets) {
            if (target.output >= fw::maxOutputs || target.output >= matrix.outputs)
                return false;
            if (seen[target.output]) return false; // Duplicate/conflicting output.
            seen[target.output] = true;
            unsigned frames = 0;
            if (plan_->compensationFor(target.from, target.to, frames) !=
                LatencyAlignment::Plan::Lookup::legal)
                return false;
            if (frames > fw::maxSyncFrames) return false;
            if (frames != 0 && target.storage == nullptr) return false;
            const fw::Alignment next{
                frames, frames ? target.storage : nullptr, true};
            accepted[target.output] = next;
            const auto& current = matrix.alignment[target.output];
            if (current.frames != next.frames ||
                current.storage != next.storage ||
                current.reset != next.reset)
                changed = true;
        }
        // Re-projecting the same plan/outputs is a real no-op once the
        // alignment and reset flag already match: return before paying the
        // bounded Matrix copy cost. A cleared reset flag still commits.
        if (!changed) return true;
        fw::Matrix candidate = matrix;
        for (const auto& target : targets)
            candidate.alignment[target.output] = accepted[target.output];
        matrix = candidate;
        return true;
    }

    PlanReceipt planReceipt() const noexcept {
        if (!clockTicket_.valid() || !laneTicket_.valid() || planOwner_ == 0 ||
            !plan_.has_value())
            return PlanReceipt{};
        return PlanReceipt{planOwner_, clockTicket_, laneTicket_, clock_.listener()};
    }

    // Derive compensation only from this lane's current approved plan and
    // matching receipt. A stale/foreign/tampered receipt or an edge not in
    // the approved plan returns false without touching lane history.
    bool compensation(const PlanReceipt& receipt, unsigned from, unsigned to,
                      unsigned& frames) const noexcept {
        const PlanReceipt current = planReceipt();
        if (!current.valid() || receipt != current) return false;
        frames = 0;
        return plan_->compensationFor(from, to, frames) ==
               LatencyAlignment::Plan::Lookup::legal;
    }

    // Process an edge only through the lane's current approved-plan receipt
    // and only when that edge is legal in the stored plan snapshot.
    bool processPlanned(const PlanReceipt& receipt, listener_provenance::InputId source,
                        unsigned from, unsigned to, std::span<const Frame> input,
                        std::span<Frame> output) noexcept {
        const PlanReceipt current = planReceipt();
        if (!current.valid() || receipt != current) return false;
        unsigned frames = 0;
        if (plan_->compensationFor(from, to, frames) !=
            LatencyAlignment::Plan::Lookup::legal)
            return false;
        return process(receipt.clock, receipt.lane, source, from, to, input, output);
    }

    bool acceptFrames(const ClockTicket& clockTicket, std::uint64_t firstFrame,
                      std::uint64_t count, unsigned inputMask) {
        if (!clockTicket_.valid() || clockTicket != clockTicket_) return false;
        return clock_.accept(clockTicket, firstFrame, count, inputMask);
    }

    bool process(const ClockTicket& clockTicket, const LaneTicket& laneTicket,
                 listener_provenance::InputId source, unsigned from, unsigned to,
                 std::span<const Frame> input, std::span<Frame> output) noexcept {
        if (!clockTicket_.valid() || clockTicket != clockTicket_ ||
            clockTicket.owner == 0 ||
            clockTicket.generation != clock_.generation() || !clock_.trusted())
            return false;
        if (!laneTicket_.valid() || laneTicket != laneTicket_ ||
            laneTicket.owner == 0 || laneTicket.lane != slot_)
            return false;
        if (session_.currentTicket(slot_) != laneTicket) return false;
        return session_.process(slot_, laneTicket, source, from, to, input, output);
    }

    const ClockTicket& clockTicket() const noexcept { return clockTicket_; }
    const LaneTicket& laneTicket() const noexcept { return laneTicket_; }
    unsigned listener() const noexcept { return clock_.listener(); }
    bool hasLaneTicket() const noexcept { return laneTicket_.valid(); }

private:
    void invalidate(ControlVersion controlVersion, const fw::Matrix& matrix,
                    std::span<const EdgeSourceBinding> bindings) {
        const auto rejected = LatencyAlignment::compute({}, {});
        (void)session_.configure(slot_, controlVersion, matrix, clock_.config(),
                                 rejected, bindings);
    }

    Clock clock_;
    ObservedListenerDelaySession& session_;
    unsigned slot_ = 0;
    ClockTicket clockTicket_{};
    LaneTicket laneTicket_{};
    std::optional<LatencyAlignment::Plan> plan_;
    std::uint64_t planOwner_ = 0;
};

static_assert(!std::is_copy_constructible_v<ListenerPlanScope> &&
              !std::is_copy_assignable_v<ListenerPlanScope> &&
              !std::is_move_constructible_v<ListenerPlanScope> &&
              !std::is_move_assignable_v<ListenerPlanScope>);
static_assert(std::is_trivially_copyable_v<ListenerPlanScope::PlanReceipt>);
static_assert(std::is_trivially_copyable_v<ListenerPlanScope::NativeAlignmentTarget>);
static_assert(std::is_trivially_copyable_v<fw::Matrix>);
static_assert(std::is_nothrow_copy_assignable_v<fw::Matrix>);
static_assert(ListenerPlanScope::stagedMatrixBytes > 0);

} // namespace fw::listener_rnd
