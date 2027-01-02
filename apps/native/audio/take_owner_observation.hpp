// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Read-only owner observation for experimental multitrack take
// freshness. This header only defines the observation shape and
// its pure admission predicate; it opens nothing, holds no
// threads and grants nothing by itself.
//
// Production producer: StudioBridge::ownerObservation() (private),
// built from the bridge's own private state -- runId, version and
// binding, the private plan receipt, pending transfer, the
// unavailable mask, the hold gate -- plus the host's canSwap()
// (foreground window) and canReview() (visible review window)
// checks. No renderer/JS request, and in particular no
// planReceipt diagnostic reply, can produce or mutate one, and
// none is exposed over the bridge request surface.
//
// Honest boundary: foreground/reviewable report window presence
// and foreground focus (on Windows, a visible, non-iconic,
// foreground window), not a user gesture or consent. A passing
// observation therefore proves the native owner state at that
// instant, not that a real user approved the take; real user
// consent remains unverified and no production host is wired to
// this gate. Tests may fabricate observations to exercise the
// pure predicate; such fabrication is test-only and never a
// production permission source.
#include <cstdint>

namespace fw {

struct OwnerObservation {
    bool running = false;
    bool foreground = false; // Host canSwap(): foreground window.
    bool reviewable = false; // Host canReview(): visible review window.
    unsigned run = 0;        // Bridge runId.
    unsigned revision = 0;   // Bridge version.
    unsigned binding = 0;    // Bridge endpoint binding ticket (0 unbound).
    bool receiptPresent = false;
    bool receiptConfirmed = false; // Private receipt confirmed by a real poll.
    bool receiptMatches = false;   // Receipt run/revision/binding == above.
    bool transferPending = false;  // A device replacement is pending.
    bool unavailable = false;      // Any input/output is unavailable.
    bool holdGate = false;         // (held && slot) || hold.closed(): safe-gated apply.
};

// Pure admission predicate: every condition must hold at once.
// A single failing condition blocks the review, and the gate
// treats a failed observation exactly like a failed capture:
// nothing is issued and the current review is untouched.
inline bool ownerObservationAllowsFreshReview(const OwnerObservation& observation) noexcept {
    return observation.running && observation.foreground && observation.reviewable &&
           observation.receiptPresent && observation.receiptConfirmed &&
           observation.receiptMatches && !observation.transferPending && !observation.unavailable &&
           !observation.holdGate;
}

} // namespace fw
