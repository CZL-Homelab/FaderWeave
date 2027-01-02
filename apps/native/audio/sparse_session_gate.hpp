// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
//
// Sparse session gate: a thin, device-free, offline control wrapper
// over one privately owned fw::sparse_exec::Executor.
//
// R&D only. This header is NOT production wiring: it opens no devices,
// files, timers, threads or network, is linked into no host, and does
// not change the production 8x8 matrix or Executor's public API.
// Nothing here authorises sound at a receiving end; a configured,
// admitted plan is still not verified sound.
//
// Why this layer exists (and what it deliberately does not redo):
//   Executor already guarantees, per install, that a failed install
//   keeps its previous internal Plan and that process() accepts only
//   the currently installed generation's ticket. That guarantee is
//   NOT live permission control: the old ticket stays valid after a
//   failed install until a new install succeeds, so a caller that
//   proposed a stop/mute and failed would keep playing the old plan.
//   This gate closes exactly that gap, and only that gap:
//     * It owns the sole Executor instance and exposes no Executor,
//       Plan, build or run entry point. process() is reachable only
//       through a ticket this gate issued for its current control
//       revision.
//     * Every TRUSTED control proposal revokes the current ticket
//       immediately, before validation or install. A failed, stale
//       or illegal proposal therefore leaves the gate with no valid
//       ticket -- fail closed -- while Executor's internal plan is
//       irrelevant because no ticket can reach it.
//     * The last successfully installed SparseState is kept only as
//       recovery configuration. It is never re-installed implicitly:
//       recovery requires a fresh trusted proposal, which issues a
//       fresh Executor generation/ticket. Re-submitting the saved
//       state is the explicit recovery path.
//     * A successful proposal stores the state byte-for-byte as
//       submitted. The gate never unmutes, unstops, reorders or
//       rewrites a plan: a stopped or muted state installs a
//       zero/fewer-edge plan (Executor compiles only Open edges) and
//       stays stopped/muted.
//
// Authority and monotonicity:
//   * submitTrusted() is the only control entry point. It accepts
//     exactly ControlSource::TrustedControl; any other value,
//     including a cast from an unknown enumerator, is rejected
//     without revoking or changing state.
//   * The gate's own controlRevision() advances by one on every
//     trusted proposal (success or failure) and never wraps. A
//     proposal whose SparseState revision is strictly below the
//     saved state's revision is a stale replay and fails closed.
//   * Tickets are Executor tickets, compared by full equality
//     (instance, generation, fingerprint). Foreign-Executor,
//     forged, stale, revoked and default tickets are all rejected
//     by process() before Executor is consulted, and Executor would
//     reject them too. Rejected process() calls publish nothing.
//
// Single-owner / non-concurrency constraint (explicit, not
// incidental): SessionGate has no locks, atomics or I/O. Exactly one
// control owner calls submitTrusted(); process() must not run
// concurrently with submitTrusted() or with another process() call.
// Callers must serialise control and audio paths externally, as for
// Executor itself. Do not share one gate across threads.
#include "audio/sparse_execution.hpp"
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

namespace fw::sparse_gate {

enum class ControlSource : unsigned { TrustedControl = 0 };

enum class GateError : unsigned {
    none = 0,
    unknown_source,          // Not TrustedControl (including unknown casts).
    stale_control,           // SparseState revision below the saved state.
    invalid_plan,            // Executor rejected the proposed plan.
    control_revision_exhausted, // controlRevision() is at UINT64_MAX.
};

inline constexpr bool isTrustedSource(ControlSource source) noexcept {
    return source == ControlSource::TrustedControl;
}

struct SubmitResult {
    bool ok = false;
    GateError error = GateError::none;
    std::uint64_t controlRevision = 0; // Gate revision after this proposal.
    std::optional<fw::sparse_exec::Executor::Ticket> ticket; // Present iff ok.
    bool operator==(const SubmitResult&) const = default;
};

class SessionGate {
public:
    SessionGate() = default;
    SessionGate(const SessionGate&) = delete;
    SessionGate& operator=(const SessionGate&) = delete;
    SessionGate(SessionGate&&) = delete;
    SessionGate& operator=(SessionGate&&) = delete;

    std::uint64_t controlRevision() const noexcept { return controlRevision_; }
    // True only while a ticket issued by the latest successful trusted
    // proposal is still current. A trusted failure revokes it.
    bool authorized() const noexcept { return currentTicket_.has_value(); }
    std::optional<fw::sparse_exec::Executor::Ticket> currentTicket() const noexcept {
        return currentTicket_;
    }
    // Last successfully installed configuration, for explicit
    // recovery only. Nullptr before the first successful proposal.
    // Never mutated by the gate after being saved.
    const SparseState* savedState() const noexcept {
        return savedState_.has_value() ? &*savedState_ : nullptr;
    }

    // The only control entry point. On a trusted proposal the current
    // ticket is revoked first, then the plan is installed. On success
    // a new ticket is issued and `state` is saved verbatim (stopped /
    // muted / roster exactly as submitted). On any failure the gate
    // stays unauthorised, the saved state is unchanged, and the caller
    // must re-propose (e.g. the saved state) to recover.
    SubmitResult submitTrusted(const SparseState& state,
                               ControlSource source = ControlSource::TrustedControl) noexcept {
        if (!isTrustedSource(source))
            return SubmitResult{false, GateError::unknown_source, controlRevision_, std::nullopt};
        if (controlRevision_ == std::numeric_limits<std::uint64_t>::max()) {
            currentTicket_.reset(); // Fail closed even at exhaustion.
            return SubmitResult{false, GateError::control_revision_exhausted,
                                controlRevision_, std::nullopt};
        }
        // Trusted proposal: revoke immediately, before any check or
        // install, so a failure below can never leave the old ticket
        // usable. The revision advances for this proposal either way.
        currentTicket_.reset();
        ++controlRevision_;
        if (savedState_ && state.revision() < savedState_->revision())
            return SubmitResult{false, GateError::stale_control, controlRevision_,
                                std::nullopt};
        try {
            SparseState draft = state; // Copy before install: a throw here
                                       // leaves no installed-but-unissued plan.
            std::optional<fw::sparse_exec::Executor::Ticket> ticket =
                executor_.install(draft);
            if (!ticket)
                return SubmitResult{false, GateError::invalid_plan, controlRevision_,
                                    std::nullopt};
            savedState_ = std::move(draft);
            currentTicket_ = *ticket;
            return SubmitResult{true, GateError::none, controlRevision_, *ticket};
        } catch (...) {
            currentTicket_.reset();
            return SubmitResult{false, GateError::invalid_plan, controlRevision_,
                                std::nullopt};
        }
    }

    // Play one block only under this gate's current ticket. Foreign,
    // forged, stale, revoked and default tickets return false with
    // every output byte-identical (checked here first; Executor
    // re-checks instance/generation/fingerprint as a second layer).
    // Must not run concurrently with submitTrusted() or process().
    bool process(const fw::sparse_exec::Executor::Ticket& ticket,
                 std::span<const fw::sparse_exec::ConstChannelBlock> inputs,
                 std::span<fw::sparse_exec::ChannelBlock> outputs) noexcept {
        if (!currentTicket_ || !(*currentTicket_ == ticket)) return false;
        return executor_.process(ticket, inputs, outputs);
    }

private:
    fw::sparse_exec::Executor executor_; // Sole instance; never exposed.
    std::optional<SparseState> savedState_; // Last successful plan, verbatim.
    std::optional<fw::sparse_exec::Executor::Ticket> currentTicket_;
    std::uint64_t controlRevision_ = 0;
};

} // namespace fw::sparse_gate
