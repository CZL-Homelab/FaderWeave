// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Pure decision mapping for a host-owned foreground consent
// prompt. Header-only, portable and linked into no host: a
// platform adapter gathers window/focus facts from its own
// windowing API and passes them here, and the bridge still
// decides through its private begin/decide re-issuance. This
// header grants nothing by itself and opens no dialog.
//
// Contract:
// - The request identity the host was given is echoed back
//   unchanged (observed == requested); a host that invents a
//   different identity fails closed. The bridge re-checks
//   run/revision/binding against a fresh issuance afterwards,
//   so the echo is a guard, not the proof.
// - The host window must be alive and foreground at prompt
//   entry and again at prompt exit. A dead window or lost
//   foreground at either end reports windowLost, never a
//   decision. Transient loss between the two checks is not
//   observable by entry/exit checks alone; a platform that
//   cannot observe it must not wire a real prompt yet.
// - A prompt already pending (re-entrant entry) denies.
// - Only an explicit approved signal approves. Rejection,
//   cancellation, dismissal and every other value --
//   including out-of-range enum values -- deny as cancelled.
//   There is no confirmation bool: a bool cannot distinguish
//   approval from rejection, cancellation or window loss.
// - The mapping is stateless and re-evaluated on every call:
//   a previous approved result is never sticky, and a later
//   loss or unknown signal denies the next prompt.
#include "take_owner_observation.hpp"

namespace fw {

enum class HostConsentSignal { approved, rejected, cancelled, dismissed, unknown };

struct HostConsentObservation {
    bool windowAlive = false;       // Host window still exists at exit.
    bool foregroundAtEntry = false; // Host window foreground when prompt opened.
    bool foregroundAtExit = false;  // Host window foreground when prompt closed.
    bool promptAlreadyPending = false; // Another prompt is already open.
    OwnerConsentRequest requested{};   // Identity the bridge issued.
    OwnerConsentRequest observed{};    // Identity the host echoes at exit.
    HostConsentSignal signal = HostConsentSignal::unknown;
};

inline bool sameConsentIdentity(const OwnerConsentRequest& a,
                                const OwnerConsentRequest& b) noexcept {
    return a.run == b.run && a.revision == b.revision && a.binding == b.binding;
}

// Owner-at-prompt eligibility only: proves the host window was
// alive and foreground at both ends and echoed the identity.
// Passing never authorizes anything; the bridge re-issues.
inline bool hostConsentOwnerAtPrompt(const HostConsentObservation& observation) noexcept {
    return observation.windowAlive && observation.foregroundAtEntry &&
           observation.foregroundAtExit && !observation.promptAlreadyPending &&
           sameConsentIdentity(observation.requested, observation.observed);
}

// Map one host prompt result to the bridge outcome. Deny by
// default: any ineligibility or unrecognised signal cancels
// (or reports window loss when the window/focus is gone).
inline OwnerConsentOutcome mapHostConsent(const HostConsentObservation& observation) noexcept {
    if (!observation.windowAlive || !observation.foregroundAtEntry ||
        !observation.foregroundAtExit)
        return OwnerConsentOutcome::windowLost;
    if (observation.promptAlreadyPending ||
        !sameConsentIdentity(observation.requested, observation.observed))
        return OwnerConsentOutcome::cancelled;
    switch (observation.signal) {
    case HostConsentSignal::approved: return OwnerConsentOutcome::approved;
    case HostConsentSignal::rejected: return OwnerConsentOutcome::rejected;
    case HostConsentSignal::cancelled:
    case HostConsentSignal::dismissed: return OwnerConsentOutcome::cancelled;
    case HostConsentSignal::unknown: return OwnerConsentOutcome::cancelled;
    default: return OwnerConsentOutcome::cancelled; // Out-of-range enum value: deny.
    }
}

} // namespace fw
