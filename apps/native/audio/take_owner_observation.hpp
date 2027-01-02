// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Read-only owner observation for experimental multitrack take
// freshness. This header only defines the diagnostic observation
// shape, its pure admission predicate, and the opaque
// owner-issued token that a freshness gate may act on; it opens
// nothing, holds no threads and grants nothing by itself.
//
// Production producer (diagnostic only): StudioBridge::ownerObservation()
// (private), built from the bridge's own private state -- runId,
// version and binding, the private plan receipt, pending transfer,
// the unavailable mask, the hold gate -- plus the host's canSwap()
// (foreground window) and canReview() (visible review window)
// checks. No renderer/JS request, and in particular no
// planReceipt diagnostic reply, can produce or mutate one, and
// none is exposed over the bridge request surface.
//
// Honest boundary: foreground/reviewable report window presence
// and foreground focus (on Windows, a visible, non-iconic,
// foreground window), not a user gesture or consent. A passing
// observation therefore proves the native owner state at that
// instant, not that a real user approved the take. The pure
// predicate below is diagnostic only: no freshness gate accepts
// an OwnerObservation as approval. Only an OwnerIssuedObservation
// -- constructed solely by the issuing StudioBridge from its own
// private state and a fresh Session plan-receipt snapshot --
// may be presented to FreshTakeGate::captureFromIssuedOwner(),
// which re-checks it against a fresh snapshot of the same
// Session object. Real user consent remains unverified and no
// production host is wired to this gate.
#include <cstdint>
#include <utility>

namespace fw {

class StudioBridge;
namespace take_freshness { class FreshTakeGate; }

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
// Diagnostic only -- a failing condition blocks, but passing
// this never authorizes anything. Kept for owner-state reporting
// and for tests that exercise the pure rule in isolation.
inline bool ownerObservationAllowsFreshReview(const OwnerObservation& observation) noexcept {
    return observation.running && observation.foreground && observation.reviewable &&
           observation.receiptPresent && observation.receiptConfirmed &&
           observation.receiptMatches && !observation.transferPending && !observation.unavailable &&
           !observation.holdGate;
}

// Opaque, move-only handle to one owner state issued by one
// StudioBridge. Every fact (issuing bridge, Session object,
// native run epoch, plan serial, run/revision/binding and the
// owner conditions) lives in private fields set only by
// StudioBridge::issueOwnerObservation(); there is no public
// constructor and no public field, so a caller cannot fabricate,
// copy, clone or edit one into validity, and a renderer, JS
// value or diagnostic reply can never produce one. Moving zeroes
// the source handle, so a token is single-use by move. The
// destructor intentionally does nothing -- it stores no pointer
// and no heap -- so dropping a token simply abandons it; only
// the issuing gate re-checks it, against a fresh snapshot of
// the same Session object and the same bridge identity.
class OwnerIssuedObservation {
public:
    OwnerIssuedObservation(const OwnerIssuedObservation&) = delete;
    OwnerIssuedObservation& operator=(const OwnerIssuedObservation&) = delete;
    OwnerIssuedObservation(OwnerIssuedObservation&& other) noexcept
        : ownerId_(other.ownerId_), sessionId_(other.sessionId_), nonce_(other.nonce_),
          run_(other.run_), revision_(other.revision_), binding_(other.binding_),
          epoch_(other.epoch_), serial_(other.serial_),
          running_(other.running_), foreground_(other.foreground_),
          reviewable_(other.reviewable_), receiptPresent_(other.receiptPresent_),
          receiptConfirmed_(other.receiptConfirmed_), receiptMatches_(other.receiptMatches_),
          transferPending_(other.transferPending_), unavailable_(other.unavailable_),
          holdGate_(other.holdGate_) {
        other.zero();
    }
    OwnerIssuedObservation& operator=(OwnerIssuedObservation&& other) noexcept {
        if (this != &other) {
            ownerId_ = other.ownerId_; sessionId_ = other.sessionId_; nonce_ = other.nonce_;
            run_ = other.run_; revision_ = other.revision_; binding_ = other.binding_;
            epoch_ = other.epoch_; serial_ = other.serial_;
            running_ = other.running_; foreground_ = other.foreground_;
            reviewable_ = other.reviewable_; receiptPresent_ = other.receiptPresent_;
            receiptConfirmed_ = other.receiptConfirmed_; receiptMatches_ = other.receiptMatches_;
            transferPending_ = other.transferPending_; unavailable_ = other.unavailable_;
            holdGate_ = other.holdGate_;
            other.zero();
        }
        return *this;
    }
    ~OwnerIssuedObservation() = default;

    // True only while this handle still holds an issued token.
    // Usability is a gate-side question (issuer, Session, epoch,
    // serial and identity are all re-checked there).
    bool issued() const noexcept { return ownerId_ != 0 && sessionId_ != 0 && nonce_ != 0; }

private:
    friend class StudioBridge;
    friend class take_freshness::FreshTakeGate;
    OwnerIssuedObservation() noexcept = default;
    // Field-by-field reset (assigning a fresh default would
    // recurse through the move assignment).
    void zero() noexcept {
        ownerId_ = 0; sessionId_ = 0; nonce_ = 0;
        run_ = 0; revision_ = 0; binding_ = 0;
        epoch_ = 0; serial_ = 0;
        running_ = false; foreground_ = false; reviewable_ = false;
        receiptPresent_ = false; receiptConfirmed_ = false;
        receiptMatches_ = false; transferPending_ = false;
        unavailable_ = false; holdGate_ = false;
    }
    OwnerIssuedObservation(std::uint64_t ownerId, std::uint64_t sessionId, std::uint64_t nonce,
                           unsigned run, unsigned revision, unsigned binding,
                           std::uint64_t epoch, std::uint64_t serial, bool running,
                           bool foreground, bool reviewable, bool receiptPresent,
                           bool receiptConfirmed, bool receiptMatches, bool transferPending,
                           bool unavailable, bool holdGate) noexcept
        : ownerId_(ownerId), sessionId_(sessionId), nonce_(nonce), run_(run),
          revision_(revision), binding_(binding), epoch_(epoch), serial_(serial),
          running_(running), foreground_(foreground), reviewable_(reviewable),
          receiptPresent_(receiptPresent), receiptConfirmed_(receiptConfirmed),
          receiptMatches_(receiptMatches), transferPending_(transferPending),
          unavailable_(unavailable), holdGate_(holdGate) {}
    // Owner-conditions check, evaluated by the gate on the
    // private fields only the issuer can set. Never a public
    // predicate over a caller-supplied struct.
    bool ownerConditionsHold() const noexcept {
        return running_ && foreground_ && reviewable_ && receiptPresent_ && receiptConfirmed_ &&
               receiptMatches_ && !transferPending_ && !unavailable_ && !holdGate_;
    }
    std::uint64_t ownerId_ = 0, sessionId_ = 0, nonce_ = 0;
    unsigned run_ = 0, revision_ = 0, binding_ = 0;
    std::uint64_t epoch_ = 0, serial_ = 0;
    bool running_ = false, foreground_ = false, reviewable_ = false, receiptPresent_ = false;
    bool receiptConfirmed_ = false, receiptMatches_ = false, transferPending_ = false;
    bool unavailable_ = false, holdGate_ = false;
};

// Explicit mock-only foreground review decision. Foreground
// presence (canSwap) and reviewability (canReview) are only
// eligibility: they let the owner open a mock review, they are
// never consent. Consent is exactly one of these decisions,
// supplied only by the trusted owner (StudioBridge, through its
// private begin/decide pair and test seams) -- never by a
// renderer, JS value, diagnostic reply, remote or macro. A
// rejection or cancellation discards the review; there is no
// "confirmed" bool to assert.
enum class MockConsentDecision { approved, rejected, cancelled };

// Host-owned foreground consent prompt. The request carries only
// the run/revision/binding identity that beginMockConsent()
// checked at begin time: no confirmation bool, no epoch or serial,
// and nothing a renderer can set. The outcome is only the host's
// report that a real user gesture happened; the bridge re-issues
// a live observation after the prompt and grants nothing on the
// report alone. windowLost covers a prompt dismissed because its
// window lost foreground or focus before a decision. A host
// that does not override the prompt denies by default.
struct OwnerConsentRequest {
    unsigned run = 0;
    unsigned revision = 0;
    unsigned binding = 0;
};
enum class OwnerConsentOutcome { approved, rejected, cancelled, windowLost };

// Opaque, move-only handle to one mock review whose eligibility
// was checked once by the owner. It records the owner, Session,
// run/revision/binding, native epoch and plan serial seen at
// begin time only; it authorizes nothing by itself. The owner
// re-issues a live observation at decision time and returns a
// fresh OwnerIssuedObservation only when an explicit approval
// arrives and the live state matches this record exactly, so
// any plan, binding, hold, transfer, stop or restart change
// between begin and decision fails closed. Only the latest
// successful begin is live: a new begin supersedes every
// earlier handle, whose decide then fails closed without
// disturbing the current review. No heap, no public
// constructor, no public fields: only StudioBridge can create
// one, and moving zeroes the source.
class MockConsent {
public:
    MockConsent(const MockConsent&) = delete;
    MockConsent& operator=(const MockConsent&) = delete;
    MockConsent(MockConsent&& other) noexcept
        : ownerId_(other.ownerId_), sessionId_(other.sessionId_), nonce_(other.nonce_),
          run_(other.run_), revision_(other.revision_), binding_(other.binding_),
          epoch_(other.epoch_), serial_(other.serial_) {
        other.zero();
    }
    MockConsent& operator=(MockConsent&& other) noexcept {
        if (this != &other) {
            ownerId_ = other.ownerId_; sessionId_ = other.sessionId_; nonce_ = other.nonce_;
            run_ = other.run_; revision_ = other.revision_; binding_ = other.binding_;
            epoch_ = other.epoch_; serial_ = other.serial_;
            other.zero();
        }
        return *this;
    }
    ~MockConsent() = default;
    bool issued() const noexcept { return ownerId_ != 0 && sessionId_ != 0 && nonce_ != 0; }

private:
    friend class StudioBridge;
    MockConsent() noexcept = default;
    void zero() noexcept {
        ownerId_ = 0; sessionId_ = 0; nonce_ = 0;
        run_ = 0; revision_ = 0; binding_ = 0;
        epoch_ = 0; serial_ = 0;
    }
    MockConsent(std::uint64_t ownerId, std::uint64_t sessionId, std::uint64_t nonce,
                unsigned run, unsigned revision, unsigned binding,
                std::uint64_t epoch, std::uint64_t serial) noexcept
        : ownerId_(ownerId), sessionId_(sessionId), nonce_(nonce), run_(run),
          revision_(revision), binding_(binding), epoch_(epoch), serial_(serial) {}
    std::uint64_t ownerId_ = 0, sessionId_ = 0, nonce_ = 0;
    unsigned run_ = 0, revision_ = 0, binding_ = 0;
    std::uint64_t epoch_ = 0, serial_ = 0;
};

} // namespace fw
