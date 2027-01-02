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
//       version.
//     * Every TRUSTED-SOURCE control proposal revokes the current
//       ticket immediately, before the version check or install. A
//       failed, stale or illegal proposal therefore leaves the gate
//       with no valid ticket -- fail closed -- while Executor's
//       internal plan is irrelevant because no ticket can reach it.
//     * The last successfully installed SparseState is kept only as
//       recovery configuration. It is never re-installed implicitly:
//       recovery requires a fresh, strictly newer control command
//       that re-approves the saved state (see Recovery below).
//     * A successful proposal stores the state byte-for-byte as
//       submitted. The gate never unmutes, unstops, reorders or
//       rewrites a plan: a stopped or muted state installs a
//       zero/fewer-edge plan (Executor compiles only Open edges) and
//       stays stopped/muted.
//
// Authority: control versions, NOT data revisions, NOT the enum.
//
//   * TrustedControl is a label, not authentication. It does not
//     prove who called, that the call was signed, or that the
//     message was not delayed or replayed. Authentication and
//     transport trust belong to the single control owner upstream
//     of this header; anyone able to call submitTrusted() with
//     TrustedControl is, by construction, that in-process owner.
//     The enum check exists only to reject non-trusted or unknown
//     source values (including casts from unknown enumerators)
//     without touching state.
//   * The single owner assigns every control command an explicit,
//     strictly increasing controlVersion starting above zero. The
//     gate keeps only the high-water mark of control versions it
//     has seen from a trusted source (highestControlVersion()). A
//     command is a new epoch only when its version is strictly
//     greater than that mark. Version 0 (the default/unset value)
//     and equal (duplicate) or lower (stale/delayed) versions are
//     rejected with stale_control and never install, never issue a
//     ticket and never move the mark. A replayed or unversioned
//     command can therefore never be mistaken for a new
//     authorisation, no matter which SparseState it carries.
//   * The mark is recorded BEFORE install, so it advances even
//     when a newer command's plan is illegal. A failed high-version
//     proposal permanently consumes its version: the old state
//     cannot be resubmitted under that version, an older version,
//     or the failed proposal's own state revision, and the only
//     way back is a new, higher-version command.
//   * SparseState::revision() is data/admission sequencing only.
//     The gate never reads it for authorisation. It is recorded on
//     the Executor plan for reference and saved verbatim here, but
//     a higher controlVersion may explicitly re-approve a lower or
//     equal data revision (recovery), and a stale controlVersion
//     may not install even a higher data revision. Permission and
//     data revision are separate axes; do not conflate them.
//   * The mark is in-memory only, for the lifetime of this gate
//     instance. Creating a new gate starts a new, unauthorised
//     epoch domain; the owner must not assume versions survive a
//     gate restart. No persistence is claimed.
//
// Recovery (explicit, not automatic):
//   After any trusted failure the gate stays unauthorised and the
//   saved state is unchanged. Recovery is a new control command:
//   copy savedState() and submit it with a controlVersion strictly
//   greater than the high-water mark. That re-approves exactly the
//   saved configuration -- including its stopped/muted edges, which
//   the gate never lifts on its own -- and issues a fresh ticket.
//   Ordinary delayed messages are not recovery: they carry an
//   already-seen version and are rejected. Nothing falls back
//   automatically.
//
// Rejected process() and caller obligations:
//   A rejected process() call publishes nothing: every output byte
//   is identical to its pre-call contents (sentinel-filled outputs
//   stay untouched). Callers must check the return value and must
//   never publish, forward or retain a buffer produced under a
//   revoked ticket, or a buffer left over from a rejected call,
//   as if it were live output. A `false` return means the buffer
//   is not authorised output, even though it was not overwritten.
//
// Single-owner / non-concurrency constraint (explicit, not
// incidental): SessionGate has no locks, atomics or I/O. Exactly
// one control owner calls submitTrusted() and assigns control
// versions; process() must not run concurrently with
// submitTrusted() or with another process() call. Callers must
// serialise control and audio paths externally, as for Executor
// itself. Do not share one gate across threads, and do not assume
// version ordering from concurrent callers.
#include "audio/sparse_execution.hpp"
#include <cstdint>
#include <optional>
#include <utility>

namespace fw::sparse_gate {

enum class ControlSource : unsigned { TrustedControl = 0 };

enum class GateError : unsigned {
    none = 0,
    unknown_source,          // Not TrustedControl (including unknown casts).
    stale_control,           // controlVersion <= highestControlVersion().
    invalid_plan,            // Executor rejected the proposed plan.
};

inline constexpr bool isTrustedSource(ControlSource source) noexcept {
    return source == ControlSource::TrustedControl;
}

struct SubmitResult {
    bool ok = false;
    GateError error = GateError::none;
    std::uint64_t controlVersion = 0;        // Version presented in this call.
    std::uint64_t highestControlVersion = 0; // Gate high-water mark after this call.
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

    // Highest trusted-source controlVersion seen so far (0 before
    // any trusted proposal). Never decreases, never wraps: a
    // strictly greater version is required for a new epoch, so
    // version 0 is stale even on a fresh gate.
    std::uint64_t highestControlVersion() const noexcept { return highestControlVersion_; }
    // True only while a ticket issued by the latest successful
    // trusted proposal is still current. Any trusted failure
    // (including stale/duplicate and invalid-plan) revokes it.
    bool authorized() const noexcept { return currentTicket_.has_value(); }
    std::optional<fw::sparse_exec::Executor::Ticket> currentTicket() const noexcept {
        return currentTicket_;
    }
    // Last successfully installed configuration, for explicit
    // recovery only. Nullptr before the first successful proposal.
    // Never mutated by the gate after being saved. Re-approving it
    // requires a new, higher controlVersion (see header Recovery).
    const SparseState* savedState() const noexcept {
        return savedState_.has_value() ? &*savedState_ : nullptr;
    }

    // The only control entry point, called by the single control
    // owner. `controlVersion` is the owner's explicit, strictly
    // increasing command version -- the sole ordering authority
    // (SparseState::revision() plays no part in it). On a
    // trusted-source proposal the current ticket is revoked first;
    // a version that is not strictly greater than the high-water
    // mark is then rejected as stale_control without installing.
    // A new epoch records the mark before install, so a rejected
    // plan still consumes its version. On success a new ticket is
    // issued and `state` is saved verbatim (stopped / muted /
    // roster exactly as submitted). On any failure the gate stays
    // unauthorised, the saved state is unchanged, and the caller
    // must recover with a new, higher-version command
    // re-approving savedState() -- never by resubmitting an older
    // or equal version.
    SubmitResult submitTrusted(const SparseState& state,
                               std::uint64_t controlVersion,
                               ControlSource source = ControlSource::TrustedControl) noexcept {
        if (!isTrustedSource(source)) {
            // Not a trusted-source proposal: no revocation, no
            // high-water movement, no state change. TrustedControl
            // is a label, not authentication (see header).
            return SubmitResult{false, GateError::unknown_source, controlVersion,
                                highestControlVersion_, std::nullopt};
        }
        // Trusted source: revoke immediately, before any check or
        // install, so a failure below can never leave the old
        // ticket usable.
        currentTicket_.reset();
        if (controlVersion <= highestControlVersion_) {
            // Unversioned, duplicate or delayed command: reject, do
            // not install, do not issue a ticket, do not move the mark.
            return SubmitResult{false, GateError::stale_control, controlVersion,
                                highestControlVersion_, std::nullopt};
        }
        // New epoch: record the high-water mark BEFORE install,
        // so an illegal plan still consumes this version.
        highestControlVersion_ = controlVersion;
        try {
            SparseState draft = state; // Copy before install: a throw here
                                       // leaves no installed-but-unissued plan.
            std::optional<fw::sparse_exec::Executor::Ticket> ticket =
                executor_.install(draft);
            if (!ticket)
                return SubmitResult{false, GateError::invalid_plan, controlVersion,
                                    highestControlVersion_, std::nullopt};
            savedState_ = std::move(draft);
            currentTicket_ = *ticket;
            return SubmitResult{true, GateError::none, controlVersion,
                                highestControlVersion_, *ticket};
        } catch (...) {
            currentTicket_.reset();
            return SubmitResult{false, GateError::invalid_plan, controlVersion,
                                highestControlVersion_, std::nullopt};
        }
    }

    // Play one block only under this gate's current ticket. Foreign,
    // forged, stale, revoked and default tickets return false with
    // every output byte-identical (checked here first; Executor
    // re-checks instance/generation/fingerprint as a second layer).
    // Callers must not publish a buffer from a rejected call.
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
    std::uint64_t highestControlVersion_ = 0; // High-water mark, see header.
};

} // namespace fw::sparse_gate
