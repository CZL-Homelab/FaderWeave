// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Device-free, single-owner adapter over one privately owned
// fw::ListenerDelaySession. It is not production wiring: it opens no device,
// thread, timer, file or network and is linked into no host.
//
// The underlying session trusts a caller-supplied open mask. This adapter
// removes that bypass: configure() derives the only accepted source mask from
// the actual Matrix snapshot through listener_policy_parity::observedAllowedMask()
// and passes that observed mask to ListenerDelaySession::configure(). A lane
// therefore cannot be configured unless:
//   * its ListenerConfig is trusted (probe and rehearsal explicitly true),
//   * the Matrix has the fixed 5x4 Interview shape,
//   * the real Interview rule isolates that listener's column, and
//   * every bound edge source is an actually active observed send that
//     survives both the Interview and R&D exclusion masks, and at least one
//     observed source remains available to that lane.
// There is no setOpenMask() or raw caller-mask configuration entry point.
//
// Authority: explicit per-lane monotonic control versions assigned by the
// single control owner, NOT Matrix recency or the underlying epoch alone.
// The underlying ListenerDelaySession also owns a process-wide, never-reused
// owner id (saturating allocation; exhaustion fails closed) and binds it
// with lane and epoch into each Ticket. process() requires the exact current
// ticket; a foreign session's ticket, a stale ticket or the other lane's
// ticket is refused with scalar-only checks (no lock or allocation).
//
//   * Every configure() carries an explicit controlVersion. The old
//     version-less form is intentionally removed so a caller cannot bypass
//     version ordering by omitting it. Each lane keeps its own high-water
//     mark (starting at 0; the first accepted command must use a version > 0)
//     and never wraps.
//   * A command is a new lane epoch only when its version is strictly greater
//     than that lane's high-water mark. Equal (duplicate) or lower
//     (stale/delayed) versions fail closed: they can never install a Matrix,
//     never reopen a closed source and never move the mark or affect the
//     other lane. Because they still invalidate the target lane first, any
//     prior authorization for that lane also stops processing.
//   * A new version records the high-water mark BEFORE validation, so a
//     failed configure() still consumes its version. The old Matrix cannot be
//     replayed under that consumed version, an older version, or a duplicate
//     command; recovery requires a strictly newer version with a fresh
//     trusted observed Matrix. The other lane's version, configuration, epoch
//     and history are untouched.
//
// Failure semantics differ deliberately from the raw session: a rejected
// configure() must not leave an old authorization publishable. For a valid
// lane slot, any failed or stale/duplicate configure() explicitly invalidates
// that lane, resets its history (advancing its epoch) while leaving the other
// lane's configuration, epoch and history untouched. Invalidation uses only
// the underlying session's per-lane beginEpoch(); the wrapper stops issuing
// tickets for the lane, and process() is refused for an invalidated lane even
// if the caller presents a ticket with the underlying current epoch.
//
// Exactly one control owner calls configure()/beginEpoch()/process(); no locks
// or atomics are added to this adapter or its process path. The underlying
// session allocates its non-reused owner id once at construction from a
// saturating atomic counter; exhaustion fails closed. Copying or moving the
// adapter is disabled so two wrappers cannot alias one lane state. The
// high-water marks are in-memory only for the lifetime of this adapter
// instance; a new instance starts fresh.
#include "listener_delay_session.hpp"
#include "listener_policy_parity.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace fw {

class ObservedListenerDelaySession {
public:
    static constexpr std::size_t kLaneCount = ListenerDelaySession::kLaneCount;
    using Epoch = ListenerDelaySession::Epoch;
    using Ticket = ListenerDelaySession::Ticket;
    using ControlVersion = std::uint64_t;
    using EdgeSourceBinding = ListenerDelaySession::EdgeSourceBinding;
    using ResourceBudget = ListenerDelaySession::ResourceBudget;

    enum class EstimateProblem : std::uint8_t {
        none,
        invalidSlot,
        staleControlVersion,
        observedMaskRefused,
        laneRejected,
    };

    // Read-only estimate of configure(). It never consumes a control
    // version, records a high-water mark, invalidates a lane, resets history
    // or changes the owner/source authorization. A stale/duplicate version
    // is reported without performing the invalidation that configure()
    // would apply.
    struct ConfigureEstimate {
        EstimateProblem problem = EstimateProblem::invalidSlot;
        ListenerDelaySession::ConfigureEstimate lane{};
        unsigned slot = 0;
        ControlVersion controlVersion = 0;
        bool ok() const noexcept { return problem == EstimateProblem::none; }
    };

    ObservedListenerDelaySession() = default;
    ObservedListenerDelaySession(const ObservedListenerDelaySession&) = delete;
    ObservedListenerDelaySession& operator=(const ObservedListenerDelaySession&) = delete;
    ObservedListenerDelaySession(ObservedListenerDelaySession&&) = delete;
    ObservedListenerDelaySession& operator=(ObservedListenerDelaySession&&) = delete;

    // Install or replace one lane using only sources observed as active in
    // `matrix` for this trusted listener configuration, under an explicit
    // strictly increasing per-lane controlVersion. A stale/duplicate version
    // is rejected after invalidating the lane (no reopen, no high-water
    // move). A new version records the mark before validation, so a rejected
    // configure() consumes it. Any rejection for a valid lane slot
    // invalidates that lane, resets only its bank history and advances only
    // its epoch; the other lane and its version are untouched. An out-of-range
    // slot is rejected without touching either lane.
    bool configure(unsigned slot, ControlVersion controlVersion,
                   const fw::Matrix& matrix,
                   const listener_provenance::ListenerConfig& config,
                   const LatencyAlignment::Plan& plan,
                   std::span<const EdgeSourceBinding> edgeSources) {
        if (slot >= kLaneCount) return false;
        if (controlVersion <= highestControlVersion_[slot]) {
            // Duplicate or delayed command: revoke any current authorization
            // for this lane and fail closed without moving the mark.
            invalidate(slot);
            return false;
        }
        // New lane epoch: record the high-water mark BEFORE validation, so a
        // rejected command still consumes this version.
        highestControlVersion_[slot] = controlVersion;
        const auto observed =
            listener_policy_parity::observedAllowedMask(matrix, config);
        if (observed.has_value() && *observed != 0 &&
            session_.configure(slot, config, *observed, plan, edgeSources)) {
            active_[slot] = true;
            return true;
        }
        invalidate(slot);
        return false;
    }

    // Actual dual-lane committed ring/metadata budget snapshot; read-only
    // even while a lane is inactive after invalidation because the underlying
    // bank may still retain its committed rings.
    ResourceBudget resourceBudget() const noexcept {
        return session_.resourceBudget();
    }

    // Pure read-only estimate of configure() including observed mask,
    // control-version ordering, per-lane validation and bank fit. It changes
    // no control version, owner, authorization, epoch, binding or history.
    ConfigureEstimate estimateConfigure(
        unsigned slot, ControlVersion controlVersion, const fw::Matrix& matrix,
        const listener_provenance::ListenerConfig& config,
        const LatencyAlignment::Plan& plan,
        std::span<const EdgeSourceBinding> edgeSources) const noexcept {
        ConfigureEstimate estimate;
        estimate.slot = slot;
        estimate.controlVersion = controlVersion;
        const auto observed =
            listener_policy_parity::observedAllowedMask(matrix, config);
        estimate.lane = session_.estimateConfigure(
            slot, config, observed.value_or(0u), plan, edgeSources);
        if (slot >= kLaneCount) {
            estimate.problem = EstimateProblem::invalidSlot;
            return estimate;
        }
        if (controlVersion <= highestControlVersion_[slot]) {
            estimate.problem = EstimateProblem::staleControlVersion;
            return estimate;
        }
        if (!observed.has_value() || *observed == 0) {
            estimate.problem = EstimateProblem::observedMaskRefused;
            return estimate;
        }
        if (!estimate.lane.ok()) {
            estimate.problem = EstimateProblem::laneRejected;
            return estimate;
        }
        estimate.problem = EstimateProblem::none;
        return estimate;
    }

    // Reset one active lane and start a new epoch without changing its
    // observed authorization. It cannot widen or bypass the matrix mask.
    bool beginEpoch(unsigned slot) {
        if (!configured(slot)) return false;
        return session_.beginEpoch(slot);
    }

    // Process one edge under the current owner-bound ticket of an active
    // lane. A foreign session ticket, stale ticket, other lane's ticket,
    // invalidated lane or otherwise rejected call publishes nothing.
    bool process(unsigned slot, const Ticket& expectedTicket,
                 listener_provenance::InputId source, unsigned from, unsigned to,
                 std::span<const Frame> input, std::span<Frame> output) noexcept {
        if (slot >= kLaneCount || !active_[slot]) return false;
        return session_.process(slot, expectedTicket, source, from, to, input, output);
    }

    bool configured(unsigned slot) const noexcept {
        return slot < kLaneCount && active_[slot] && session_.configured(slot);
    }
    // Diagnostic epoch value only; process() accepts only currentTicket().
    Epoch epoch(unsigned slot) const noexcept {
        return slot < kLaneCount ? session_.epoch(slot) : 0;
    }
    // Current owner-bound ticket, only while this adapter has an active
    // authorization for the lane. Invalidated or unconfigured lanes issue
    // no ticket (invalid default), so an inactive lane cannot be replayed.
    Ticket currentTicket(unsigned slot) const noexcept {
        if (slot >= kLaneCount || !active_[slot]) return Ticket{};
        return session_.currentTicket(slot);
    }
    // Highest controlVersion accepted or rejected as new for this lane
    // (0 before any explicit command). Never moves for stale/duplicate calls.
    ControlVersion highestControlVersion(unsigned slot) const noexcept {
        return slot < kLaneCount ? highestControlVersion_[slot] : 0;
    }
    unsigned openMask(unsigned slot) const noexcept {
        return configured(slot) ? session_.openMask(slot) : 0;
    }
    unsigned allowedMask(unsigned slot) const noexcept {
        return configured(slot) ? session_.allowedMask(slot) : 0;
    }

private:
    void invalidate(unsigned slot) noexcept {
        active_[slot] = false;
        if (session_.configured(slot)) {
            // Per-lane reset + epoch advance; if the epoch is exhausted the
            // lane remains inactive and process() stays refused.
            (void)session_.beginEpoch(slot);
        }
    }

    ListenerDelaySession session_;
    std::array<bool, kLaneCount> active_{};
    std::array<ControlVersion, kLaneCount> highestControlVersion_{};
};

} // namespace fw
