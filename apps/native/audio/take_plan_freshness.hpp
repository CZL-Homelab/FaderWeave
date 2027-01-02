// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Freshness bridge between a local foreground review and the
// multitrack take coordinator's authorization gate.
//
// Experimental and test-only: header-only, linked into no library
// or host, and used only by synthetic probe fixtures with in-memory
// sinks. It is not wired into Recorder, Session's recording path or
// StudioBridge, adds no production action and starts no audio.
//
// What it closes: TakeAuthorization::arm trusts a caller-supplied
// `foregroundConfirmed` bool and never re-checks that the plan the
// user reviewed is still the plan the worker applied. This bridge
// captures a review only when a fresh read-only Session plan
// receipt snapshot shows a running run whose accepted and applied
// plan receipts are exactly equal (and non-zero) under a non-zero
// native run epoch, and re-reads that snapshot before every arm,
// bind and begin. The snapshot reads only phase, run epoch and the
// two serials under the Session mutex: it does not clear
// swapTicket, updated or meters, retires no sync storage and does
// not join a terminal worker, so a freshness check can never
// swallow an event the owner's next Session::poll() must deliver
// (the real StudioBridge poll consumes those exactly once). A superseded serial, a lagging
// applied receipt, a terminal or idle phase, an unknown (0) epoch
// or receipt, a changed epoch, a changed run/revision/binding, a
// changed query, a foreign issuer or a request that no longer
// matches the captured approval poisons the capture (or expires
// the active approval, for bind/begin): it can never arm, bind or
// begin. The epoch is issued by Session itself, is monotonic for
// the life of one Session object and is never reused, so a
// restart that re-issues plan serial 1 still presents a different
// epoch even when no poll ever observed the intervening stop.
// Only a fresh, explicit LocalForeground approval with an exact
// native epoch and accepted/applied match is handed to the
// original gate, which still rejects Scene, Phone, Macro and
// Reconnect sources itself. A gate rejection (for example a
// wrong generation) does not burn the capture.
//
// Honest boundaries: the Session layer exposes phase, the run
// epoch and the two serials. Run, revision, binding and the
// query number are owner-supplied identities (the same values
// StudioBridge keeps as runId/version/binding and the JS
// plan-receipt cache keeps as its bounded query sequence);
// this bridge binds an approval to the exact identity and
// query presented at capture and requires the caller to
// re-present the current identity at every step, but it
// cannot itself prove the caller presented the current one.
// The native epoch is independent of those caller tokens: it
// distinguishes runs on its own, while the identity still
// distinguishes reviewed plans within a run. The bridge takes
// a fixed Session reference and a coordinator reference only:
// there is no poll callable, cache or diagnostic input, so a
// JS plan-receipt diagnostic can never grant, refresh or
// substitute for a native approval. Polling is host-thread
// only, exactly like Session::poll, and the bridge holds no
// threads, timers, queues or sinks of its own. The referenced
// Session and coordinator must outlive the bridge. A
// diagnostic receipt alone never authorizes a take, and only
// armFresh forwards to the gate. Production-shaped capture
// goes through captureFromIssuedOwner() with an opaque token
// issued by the bound StudioBridge and re-checked against a
// fresh snapshot of this gate's own Session; the R&D
// assertion capture() trusts caller-supplied source and
// confirmation values and is not a production safety entry.
// Mock foreground consent (begin/decide on StudioBridge) only
// yields such a token after an explicit approval and a second
// live issuance matching the first exactly. No real host
// authorization or consent UI is wired to this R&D gate, and
// real user consent remains unverified. There is exactly one
// foreground owner review at a time: a successful capture supersedes every
// earlier unused capture, owner cancelReview() /
// revokeAllCaptures() revoke unused captures, and finish() /
// cancel() / stop() revoke every unused capture and drop any
// active approval. A failed capture changes nothing, so it
// never swallows the current review. A handle's destructor
// intentionally does nothing -- it stores no pointer -- so a
// dropped handle simply stays in the registry until the
// owner supersedes, cancels, revokes or stops it. A capture is an opaque,
// move-only handle to an entry in the issuing gate's own
// bounded registry: it carries no epoch, serial, issuer,
// identity or approval fields of its own, so a caller cannot
// copy, clone, fabricate or edit one into validity. The gate
// re-checks its registry entry and a fresh snapshot on every arm,
// bind and begin, never a caller-supplied flag.
#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include "multitrack_take.hpp"
#include "take_owner_observation.hpp"
#include "session.hpp"
#include "take_authorization.hpp"

namespace fw::take_freshness {

using multitrack_take::BindResult;
using multitrack_take::CoordinatorError;
using multitrack_take::MultiTrackTakeCoordinator;
using multitrack_take::SinkBinding;
using take_authorization::ArmRequest;
using take_authorization::TakeError;
using take_authorization::TakeResult;
using take_authorization::TakeSource;
using take_authorization::TakeTicket;

// Caller-owned bounded query sequence, mirroring the JS
// plan-receipt cache (PLAN_RECEIPT_QUERY_MAX). 0 is "unknown".
inline constexpr std::uint64_t kMaxQuery = 2147483647;
// Bound on the gate's capture registry. No map, no heap, no
// unbounded history: a fixed array, scanned linearly. At most
// one capture is live (unused) per gate at a time -- a new
// successful capture supersedes the previous unused one, so
// repeated open/close cycles cannot fill the registry with
// live entries. Dead (consumed / poisoned / superseded /
// revoked) slots may be reclaimed by a later capture, but
// capture tokens are never reused, so a reclaimed handle
// still fails closed. The all-slots-live refusal in capture()
// is kept as a fail-closed defensive bound only.
inline constexpr std::size_t kMaxIssuedCaptures = 32;

enum class FreshnessError {
    none,
    no_capture,        // No active approval (bind/begin before a fresh arm).
    consumed,          // This capture already armed a take.
    poisoned,          // This capture was invalidated by a freshness failure.
    superseded,        // A newer valid capture replaced this unused review.
    revoked,           // Owner cancel/revoke, or finish/cancel/stop, ended this unused review.
    unknown_capture,   // Handle is moved-from, never issued by this gate,
                       // or its registry slot was reclaimed after death.
    wrong_issuer,      // Capture was issued by a different coordinator's gate.
    approval_mismatch, // Arm request no longer matches the captured approval.
    identity_mismatch, // Re-presented run/revision/binding differ from capture.
    query_unknown,     // Query is 0 or above kMaxQuery.
    query_mismatch,    // Re-presented query differs from capture.
    not_running,       // Fresh poll phase is not running.
    epoch_unknown,     // Fresh poll run epoch is 0 (terminal or exhausted).
    epoch_mismatch,    // Fresh poll run epoch differs from captured epoch.
    unknown_receipt,   // Fresh poll accepted/applied is 0.
    serial_mismatch,   // Fresh poll accepted/applied differ from captured serial.
};

// Owner-supplied identity of the reviewed plan. Run and revision
// are 1-based; binding is the bridge-level endpoint ticket (0 when
// unbound); query is the bounded sequence of the query that
// produced the applied observation.
struct PlanIdentity {
    unsigned run = 0;
    unsigned revision = 0;
    unsigned binding = 0;
    std::uint64_t query = 0;

    bool operator==(const PlanIdentity&) const = default;
};

inline bool isValidIdentity(const PlanIdentity& identity) noexcept {
    return identity.run >= 1 && identity.revision >= 1 && identity.query >= 1 &&
           identity.query <= kMaxQuery;
}

// Opaque, move-only handle to one review captured against one
// fresh snapshot. The handle itself carries only the issuing gate's
// identity and a never-reused capture token; every approval
// fact (identity, epoch, serial, issuer, source, confirmation)
// lives in the issuing FreshTakeGate's bounded registry and is
// re-checked there on armFresh. There are no public fields and
// no public constructor, so a caller cannot fabricate, clone or
// edit a capture: copying is deleted, moving zeroes the source
// handle (which then fails closed as unknown_capture), and
// armFresh judges the registry entry, never a caller flag.
// issued() reports only that this handle still holds a token;
// usability is a gate-side question (live / consumed / poisoned).
class FreshCapture {
public:
    FreshCapture(const FreshCapture&) = delete;
    FreshCapture& operator=(const FreshCapture&) = delete;
    FreshCapture(FreshCapture&& other) noexcept
        : gateId_(other.gateId_), token_(other.token_) {
        other.gateId_ = 0;
        other.token_ = 0;
    }
    FreshCapture& operator=(FreshCapture&& other) noexcept {
        if (this != &other) {
            gateId_ = other.gateId_;
            token_ = other.token_;
            other.gateId_ = 0;
            other.token_ = 0;
        }
        return *this;
    }
    // Intentionally default: the handle stores only ids, never
    // a pointer into a gate, so destroying or dropping it can
    // never touch (or resurrect) a registry entry. Only the
    // issuing gate may supersede, revoke, consume or poison it.
    ~FreshCapture() = default;

    bool issued() const noexcept { return gateId_ != 0 && token_ != 0; }

private:
    friend class FreshTakeGate;
    FreshCapture(std::uint64_t gateId, std::uint64_t token) noexcept
        : gateId_(gateId), token_(token) {}
    std::uint64_t gateId_ = 0;
    std::uint64_t token_ = 0;
};

struct FreshArmResult {
    bool ok = false;
    TakeError authorization = TakeError::none; // Gate result when freshness passed.
    FreshnessError freshness = FreshnessError::none;
};

struct FreshBindResult {
    bool ok = false;
    CoordinatorError coordinator = CoordinatorError::none; // Coordinator result when freshness passed.
    FreshnessError freshness = FreshnessError::none;
};

struct FreshBeginResult {
    bool ok = false;
    TakeError authorization = TakeError::none;
    FreshnessError freshness = FreshnessError::none;
    std::optional<TakeTicket> ticket{};
};

class FreshTakeGate {
public:
    // The gate reads plan receipt snapshots from exactly this Session, by fixed reference, on
    // every freshness check. Only the synthetic probe path is
    // exercised by tests; no device or host backend is involved.
    // Standalone (host-unlinked) gate: no owner identity is bound,
    // so captureFromIssuedOwner() always fails closed on it. The
    // assertion capture() below remains an R&D/test-only path.
    FreshTakeGate(MultiTrackTakeCoordinator& coordinator, fw::Session& session)
        : coordinator_(coordinator), session_(session), gateId_(nextGateId()) {}
    // Owner-bound gate: captureFromIssuedOwner() only accepts
    // tokens issued by the StudioBridge with this ownerId and
    // re-checked against this gate's Session object.
    FreshTakeGate(MultiTrackTakeCoordinator& coordinator, fw::Session& session,
                  std::uint64_t ownerId)
        : coordinator_(coordinator), session_(session), gateId_(nextGateId()),
          ownerId_(ownerId) {}

    fw::Session& session() noexcept { return session_; }
    const fw::Session& session() const noexcept { return session_; }

    FreshTakeGate(const FreshTakeGate&) = delete;
    FreshTakeGate& operator=(const FreshTakeGate&) = delete;
    FreshTakeGate(FreshTakeGate&&) = delete;
    FreshTakeGate& operator=(FreshTakeGate&&) = delete;

    MultiTrackTakeCoordinator& coordinator() noexcept { return coordinator_; }
    const MultiTrackTakeCoordinator& coordinator() const noexcept { return coordinator_; }
    bool hasFreshApproval() const noexcept { return active_.has_value(); }

    // True while exactly one unused capture awaits an arm. An
    // armed approval (hasFreshApproval) implies no live capture.
    bool hasLiveCapture() const noexcept {
        for (const IssuedCapture& entry : issued_)
            if (entry.occupied && entry.state == IssuedCapture::State::live) return true;
        return false;
    }

    // Owner cancel of exactly one unused review. Returns true
    // only when a live entry for this handle became revoked.
    // Foreign, moved-from, unknown, consumed, poisoned,
    // superseded or already-revoked handles return false and
    // change nothing; in particular, cancelling the consumed
    // handle of an armed take does not expire its approval.
    bool cancelReview(const FreshCapture& capture) noexcept {
        if (capture.gateId_ != gateId_) return false;
        IssuedCapture* entry = findIssued(capture);
        if (entry == nullptr || entry->state != IssuedCapture::State::live) return false;
        entry->state = IssuedCapture::State::revoked;
        return true;
    }

    // Owner revoke/expire of every unused review on this gate:
    // all live entries become revoked, and the number revoked
    // is returned. This recovers slots held by dropped handles
    // without a replacement capture. It does not touch consumed
    // entries or an already-armed approval; use stop()/cancel()
    // to end an armed take.
    std::size_t revokeAllCaptures() noexcept {
        std::size_t revoked = 0;
        for (IssuedCapture& entry : issued_) {
            if (entry.occupied && entry.state == IssuedCapture::State::live) {
                entry.state = IssuedCapture::State::revoked;
                ++revoked;
            }
        }
        return revoked;
    }

    // R&D/test-only assertion capture, retained for synthetic
    // probe fixtures that exercise the freshness checks in
    // isolation. It trusts the caller-supplied source and
    // confirmation values, so it is NOT a production safety
    // entry: production-shaped capture goes through
    // captureFromIssuedOwner() with an owner-issued token.
    // Capture a review from one read-only plan receipt snapshot
    // (never Session::poll, so no status event is consumed).
    // Returns nullopt unless the
    // identity is valid, a registry slot is free (or a dead entry
    // can be reclaimed), a never-reused capture token is
    // available and the fresh snapshot is running with a non-zero
    // epoch and accepted == applied != 0. Only a successful
    // capture supersedes earlier unused captures: every failed
    // attempt returns before touching the registry, so it can
    // never swallow the current review. The approval facts are
    // recorded only in this gate's registry; the returned handle
    // is an opaque token for that entry. Capturing changes
    // nothing in the coordinator and never touches a sink.
    std::optional<FreshCapture> capture(PlanIdentity identity, TakeSource source,
                                        bool foregroundConfirmed) {
        if (gateId_ == 0 || !isValidIdentity(identity)) return std::nullopt;
        const fw::PlanReceiptSnapshot receipt = session_.planReceiptSnapshot();
        if (receipt.phase != fw::Phase::running || receipt.runEpoch == 0 ||
            receipt.planAccepted == 0 || receipt.planApplied == 0 ||
            receipt.planAccepted != receipt.planApplied)
            return std::nullopt;
        IssuedCapture* slot = findFreeSlot();
        if (slot == nullptr) return std::nullopt; // All slots live: fail closed.
        const std::uint64_t token = nextCaptureToken();
        if (token == 0) return std::nullopt; // Capture token space exhausted.
        // Success only from here: this review is now the single
        // owner review, so every earlier unused capture dies.
        for (IssuedCapture& entry : issued_) {
            if (&entry != slot && entry.occupied &&
                entry.state == IssuedCapture::State::live)
                entry.state = IssuedCapture::State::superseded;
        }
        *slot = IssuedCapture{};
        slot->occupied = true;
        slot->gateId = gateId_;
        slot->token = token;
        slot->identity = identity;
        slot->epoch = receipt.runEpoch;
        slot->serial = receipt.planAccepted;
        slot->issuer = coordinator_.authorization().issuer();
        slot->source = source;
        slot->foregroundConfirmed = foregroundConfirmed;
        slot->state = IssuedCapture::State::live;
        return FreshCapture{gateId_, token};
    }

    // Owner-issued capture: the only production-shaped entry.
    // Accepts only an opaque OwnerIssuedObservation token, by
    // move (single-use: the caller's handle is zeroed even on
    // failure), issued by the StudioBridge bound to this gate.
    // The gate re-checks the token's private fields against a
    // fresh Session snapshot of this gate's own Session object:
    // same sessionId, running phase, token epoch and
    // accepted == applied == token serial, and identity exactly
    // equal to the token's run/revision/binding. An all-true
    // diagnostic OwnerObservation, a token from another bridge
    // or Session (even with identical run/revision/binding), a
    // moved-from or default token, or a token whose plan has
    // since moved all return nullopt without touching the
    // registry. A passing token delegates to capture() with
    // LocalForeground / true, which re-checks the snapshot
    // again; no caller-supplied source or confirmation bool is
    // ever trusted on this path.
    std::optional<FreshCapture> captureFromIssuedOwner(PlanIdentity identity,
                                                       OwnerIssuedObservation token) {
        if (ownerId_ == 0 || !token.issued() || token.ownerId_ != ownerId_ ||
            !token.ownerConditionsHold())
            return std::nullopt;
        if (!isValidIdentity(identity) || identity.run != token.run_ ||
            identity.revision != token.revision_ || identity.binding != token.binding_)
            return std::nullopt;
        const fw::PlanReceiptSnapshot receipt = session_.planReceiptSnapshot();
        if (receipt.sessionId == 0 || receipt.sessionId != token.sessionId_ ||
            receipt.phase != fw::Phase::running || receipt.runEpoch != token.epoch_ ||
            receipt.planAccepted == 0 || receipt.planApplied == 0 ||
            receipt.planAccepted != token.serial_ || receipt.planApplied != token.serial_)
            return std::nullopt;
        return capture(identity, TakeSource::LocalForeground, true);
    }

    // Arm through the original gate only when this gate's registry
    // still holds a live entry for the handle, the re-presented
    // identity and query match that entry, the request still
    // matches the entry's approval, and a fresh snapshot shows running
    // with the entry's epoch and accepted == applied == entry
    // serial. Any failure leaves the coordinator untouched; a
    // freshness failure poisons the registry entry (the handle
    // cannot be edited back to life), a gate rejection neither
    // poisons nor consumes it, so a wrong-generation arm may be
    // retried with the same handle. A successful arm consumes
    // the entry: presenting the same handle again fails closed.
    FreshArmResult armFresh(const FreshCapture& capture, PlanIdentity current,
                            const ArmRequest& request) {
        if (capture.gateId_ != gateId_) {
            return {false, TakeError::none,
                    capture.gateId_ == 0 ? FreshnessError::unknown_capture
                                         : FreshnessError::wrong_issuer};
        }
        IssuedCapture* entry = findIssued(capture);
        if (entry == nullptr)
            return {false, TakeError::none, FreshnessError::unknown_capture};
        if (entry->state == IssuedCapture::State::consumed)
            return {false, TakeError::none, FreshnessError::consumed};
        if (entry->state == IssuedCapture::State::poisoned)
            return {false, TakeError::none, FreshnessError::poisoned};
        if (entry->state == IssuedCapture::State::superseded)
            return {false, TakeError::none, FreshnessError::superseded};
        if (entry->state == IssuedCapture::State::revoked)
            return {false, TakeError::none, FreshnessError::revoked};
        if (entry->issuer != coordinator_.authorization().issuer()) {
            entry->state = IssuedCapture::State::poisoned;
            return {false, TakeError::none, FreshnessError::wrong_issuer};
        }
        if (request.source != entry->source ||
            request.foregroundConfirmed != entry->foregroundConfirmed) {
            entry->state = IssuedCapture::State::poisoned;
            return {false, TakeError::none, FreshnessError::approval_mismatch};
        }
        FreshnessError presentation = FreshnessError::none;
        if (!presentationOk(current, entry->identity, presentation)) {
            entry->state = IssuedCapture::State::poisoned;
            return {false, TakeError::none, presentation};
        }
        FreshnessError pollError = FreshnessError::none;
        if (!pollFresh(entry->epoch, entry->serial, pollError)) {
            entry->state = IssuedCapture::State::poisoned;
            return {false, TakeError::none, pollError};
        }
        const TakeResult result = coordinator_.arm(request);
        if (!result.ok) return {false, result.error, FreshnessError::none};
        // The armed review is the only live one; revoke any other
        // unused entry defensively so it cannot arm after stop.
        for (IssuedCapture& other : issued_) {
            if (&other != entry && other.occupied &&
                other.state == IssuedCapture::State::live)
                other.state = IssuedCapture::State::revoked;
        }
        entry->state = IssuedCapture::State::consumed;
        active_ = ActiveApproval{entry->identity, entry->epoch, entry->serial, entry->issuer,
                                 entry->source, entry->foregroundConfirmed};
        return {true, TakeError::none, FreshnessError::none};
    }

    // Bind sinks only when an active fresh approval exists, the
    // re-presented identity and query still match it, and a fresh
    // poll still shows the captured epoch and serial applied.
    // A freshness
    // failure expires the active approval and leaves the gate
    // Armed with no sink touched; the caller must stop() the
    // coordinator and capture a new approval.
    FreshBindResult bindFresh(std::span<const SinkBinding> bindings,
                              std::string_view expectedDestination,
                              std::uint64_t expectedGeneration, PlanIdentity current) {
        if (!active_) return {false, CoordinatorError::none, FreshnessError::no_capture};
        FreshnessError presentation = FreshnessError::none;
        if (!presentationOk(current, active_->identity, presentation)) {
            active_.reset();
            return {false, CoordinatorError::none, presentation};
        }
        FreshnessError pollError = FreshnessError::none;
        if (!pollFresh(active_->epoch, active_->serial, pollError)) {
            active_.reset();
            return {false, CoordinatorError::none, pollError};
        }
        const BindResult result =
            coordinator_.bindSinks(bindings, expectedDestination, expectedGeneration);
        return {result.ok, result.error, FreshnessError::none};
    }

    // Begin only when an active fresh approval exists and a fresh
    // poll still shows the captured epoch and serial applied on a
    // running session. Same expiry rule as bindFresh.
    FreshBeginResult beginFresh(std::uint64_t expectedGeneration, PlanIdentity current) {
        if (!active_) return {false, TakeError::none, FreshnessError::no_capture, std::nullopt};
        FreshnessError presentation = FreshnessError::none;
        if (!presentationOk(current, active_->identity, presentation)) {
            active_.reset();
            return {false, TakeError::none, presentation, std::nullopt};
        }
        FreshnessError pollError = FreshnessError::none;
        if (!pollFresh(active_->epoch, active_->serial, pollError)) {
            active_.reset();
            return {false, TakeError::none, pollError, std::nullopt};
        }
        const auto begun = coordinator_.begin(expectedGeneration);
        return {begun.first.ok, begun.first.error, FreshnessError::none, begun.second};
    }

    // Forward terminal transitions, drop the active approval and
    // revoke every unused capture: a finished, cancelled or
    // stopped take keeps no freshness that a later call could
    // replay, even when the Session still polls the same epoch
    // and serial. The revocation happens whether or not the
    // coordinator transition itself succeeded (for example,
    // cancel()/finish() from idle report wrong_state, but the
    // owner's review is over either way).
    TakeResult finish() {
        const TakeResult result = coordinator_.finish();
        active_.reset();
        revokeAllCaptures();
        return result;
    }
    TakeResult cancel() {
        const TakeResult result = coordinator_.cancel();
        active_.reset();
        revokeAllCaptures();
        return result;
    }
    TakeResult stop() {
        const TakeResult result = coordinator_.stop();
        active_.reset();
        revokeAllCaptures();
        return result;
    }

private:
    // Gate-owned record of one issued capture. This, not the
    // handle, is the authority on usability: live entries may
    // arm once, consumed entries never arm again, and poisoned,
    // superseded and revoked entries never revive. Slots are
    // reclaimed only after the entry is dead, and only when no
    // free slot remains.
    struct IssuedCapture {
        enum class State { live, consumed, poisoned, superseded, revoked };
        bool occupied = false;
        std::uint64_t gateId = 0;
        std::uint64_t token = 0;
        PlanIdentity identity{};
        std::uint64_t epoch = 0;
        std::uint64_t serial = 0;
        std::uint64_t issuer = 0;
        TakeSource source = TakeSource::LocalForeground;
        bool foregroundConfirmed = false;
        State state = State::live;
    };

    // Process-wide, never reused (same scheme as
    // TakeAuthorization's issuer ids): 0 on exhaustion, which
    // makes every capture on that gate fail closed.
    static std::uint64_t nextGateId() noexcept {
        static std::atomic<std::uint64_t> counter{1};
        std::uint64_t current = counter.load(std::memory_order_relaxed);
        while (current != std::numeric_limits<std::uint64_t>::max()) {
            if (counter.compare_exchange_weak(current, current + 1, std::memory_order_relaxed))
                return current;
        }
        return 0;
    }

    std::uint64_t nextCaptureToken() noexcept {
        if (captureTokenExhausted_ ||
            nextCaptureToken_ == std::numeric_limits<std::uint64_t>::max()) {
            captureTokenExhausted_ = true;
            return 0;
        }
        return nextCaptureToken_++;
    }

    IssuedCapture* findIssued(const FreshCapture& capture) noexcept {
        if (!capture.issued()) return nullptr;
        for (IssuedCapture& entry : issued_) {
            if (entry.occupied && entry.gateId == gateId_ && entry.token == capture.token_)
                return &entry;
        }
        return nullptr;
    }

    // Prefer an unoccupied slot; otherwise reclaim the first
    // dead entry (anything not live). Never returns a live
    // entry, so capture() can safely supersede the old live
    // entry only after the new slot and token are secured.
    IssuedCapture* findFreeSlot() noexcept {
        for (IssuedCapture& entry : issued_) {
            if (!entry.occupied) return &entry;
        }
        for (IssuedCapture& entry : issued_) {
            if (entry.state != IssuedCapture::State::live) return &entry;
        }
        return nullptr;
    }

    struct ActiveApproval {
        PlanIdentity identity{};
        std::uint64_t epoch = 0;
        std::uint64_t serial = 0;
        std::uint64_t issuer = 0;
        TakeSource source = TakeSource::LocalForeground;
        bool foregroundConfirmed = false;
    };

    // Identity/query presentation check: pure, no mutation. A
    // valid-but-different identity means the reviewed plan is no
    // longer current; a different query means a newer query cycle
    // superseded it; an invalid identity fails closed, with the
    // query reported unknown when that is the invalid part.
    static bool presentationOk(const PlanIdentity& current, const PlanIdentity& expected,
                               FreshnessError& error) noexcept {
        if (!isValidIdentity(current)) {
            error = current.query < 1 || current.query > kMaxQuery ? FreshnessError::query_unknown
                                                                   : FreshnessError::identity_mismatch;
            return false;
        }
        if (current.run != expected.run || current.revision != expected.revision ||
            current.binding != expected.binding) {
            error = FreshnessError::identity_mismatch;
            return false;
        }
        if (current.query != expected.query) {
            error = FreshnessError::query_mismatch;
            return false;
        }
        return true;
    }

    // One fresh read-only plan receipt snapshot against the
    // captured epoch and serial: pure apart from the snapshot
    // itself (which mutates nothing in the Session), no
    // mutation. Callers poison or expire their approval on
    // failure.
    bool pollFresh(std::uint64_t epoch, std::uint64_t serial, FreshnessError& error) const {
        const fw::PlanReceiptSnapshot receipt = session_.planReceiptSnapshot();
        if (receipt.phase != fw::Phase::running) {
            error = FreshnessError::not_running;
            return false;
        }
        if (receipt.runEpoch == 0) {
            error = FreshnessError::epoch_unknown;
            return false;
        }
        if (receipt.runEpoch != epoch) {
            error = FreshnessError::epoch_mismatch;
            return false;
        }
        if (receipt.planAccepted == 0 || receipt.planApplied == 0) {
            error = FreshnessError::unknown_receipt;
            return false;
        }
        if (receipt.planAccepted != serial || receipt.planApplied != serial) {
            error = FreshnessError::serial_mismatch;
            return false;
        }
        return true;
    }

    MultiTrackTakeCoordinator& coordinator_;
    fw::Session& session_;
    std::optional<ActiveApproval> active_;
    std::uint64_t gateId_ = 0;
    std::uint64_t ownerId_ = 0; // Bound StudioBridge identity; 0 = standalone.
    std::array<IssuedCapture, kMaxIssuedCaptures> issued_{};
    std::uint64_t nextCaptureToken_ = 1;
    bool captureTokenExhausted_ = false;
};

} // namespace fw::take_freshness
