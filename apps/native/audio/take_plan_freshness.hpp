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
// captures a review only when a fresh Session poll shows a running
// run whose accepted and applied plan receipts are exactly equal
// (and non-zero) under a non-zero native run epoch, and re-polls
// before every arm, bind and begin. A superseded serial, a lagging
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
// diagnostic receipt alone never authorizes a take: capture
// still requires the explicit source and confirmation
// values, and only armFresh forwards to the gate.
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include "multitrack_take.hpp"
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

enum class FreshnessError {
    none,
    no_capture,        // No active approval (bind/begin before a fresh arm).
    consumed,          // This capture already armed a take.
    poisoned,          // This capture was invalidated by a freshness failure.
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

// A review captured against one fresh poll. Mutable on purpose:
// armFresh poisons or consumes it in place, so a stale copy held
// by the caller cannot be replayed silently.
struct FreshCapture {
    PlanIdentity identity{};
    std::uint64_t epoch = 0;   // Captured native Session run epoch.
    std::uint64_t serial = 0;  // Captured accepted == applied serial.
    std::uint64_t issuer = 0;  // Gate issuer that must arm from this capture.
    TakeSource source = TakeSource::LocalForeground;
    bool foregroundConfirmed = false;
    bool poisoned = false;
    bool consumed = false;

    bool usable() const noexcept { return epoch != 0 && serial != 0 && !poisoned && !consumed; }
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
    // The gate polls exactly this Session, by fixed reference, on
    // every freshness check. Only the synthetic probe path is
    // exercised by tests; no device or host backend is involved.
    FreshTakeGate(MultiTrackTakeCoordinator& coordinator, fw::Session& session)
        : coordinator_(coordinator), session_(session) {}

    fw::Session& session() noexcept { return session_; }
    const fw::Session& session() const noexcept { return session_; }

    FreshTakeGate(const FreshTakeGate&) = delete;
    FreshTakeGate& operator=(const FreshTakeGate&) = delete;
    FreshTakeGate(FreshTakeGate&&) = delete;
    FreshTakeGate& operator=(FreshTakeGate&&) = delete;

    MultiTrackTakeCoordinator& coordinator() noexcept { return coordinator_; }
    const MultiTrackTakeCoordinator& coordinator() const noexcept { return coordinator_; }
    bool hasFreshApproval() const noexcept { return active_.has_value(); }

    // Capture a review, polling once. Returns nullopt unless the
    // identity is valid and the fresh poll is running with a
    // non-zero epoch and accepted == applied != 0. Capturing
    // changes nothing in the
    // coordinator and never touches a sink.
    std::optional<FreshCapture> capture(PlanIdentity identity, TakeSource source,
                                        bool foregroundConfirmed) const {
        if (!isValidIdentity(identity)) return std::nullopt;
        const fw::Status status = session_.poll();
        if (status.phase != fw::Phase::running || status.runEpoch == 0 ||
            status.planAccepted == 0 || status.planApplied == 0 ||
            status.planAccepted != status.planApplied)
            return std::nullopt;
        return FreshCapture{identity, status.runEpoch, status.planAccepted,
                            coordinator_.authorization().issuer(), source,
                            foregroundConfirmed, false, false};
    }

    // Arm through the original gate only when the capture is still
    // usable, the re-presented identity and query match it, the
    // request still matches the captured approval, and a fresh
    // poll shows running with the captured epoch and accepted ==
    // applied == captured serial. Any failure leaves the
    // coordinator untouched; a freshness failure poisons the
    // capture, a gate rejection does not.
    FreshArmResult armFresh(FreshCapture& capture, PlanIdentity current,
                            const ArmRequest& request) {
        if (!capture.usable())
            return {false, TakeError::none,
                    capture.consumed ? FreshnessError::consumed : FreshnessError::poisoned};
        if (capture.issuer != coordinator_.authorization().issuer()) {
            capture.poisoned = true;
            return {false, TakeError::none, FreshnessError::wrong_issuer};
        }
        if (request.source != capture.source ||
            request.foregroundConfirmed != capture.foregroundConfirmed) {
            capture.poisoned = true;
            return {false, TakeError::none, FreshnessError::approval_mismatch};
        }
        FreshnessError presentation = FreshnessError::none;
        if (!presentationOk(current, capture.identity, presentation)) {
            capture.poisoned = true;
            return {false, TakeError::none, presentation};
        }
        FreshnessError pollError = FreshnessError::none;
        if (!pollFresh(capture.epoch, capture.serial, pollError)) {
            capture.poisoned = true;
            return {false, TakeError::none, pollError};
        }
        const TakeResult result = coordinator_.arm(request);
        if (!result.ok) return {false, result.error, FreshnessError::none};
        capture.consumed = true;
        active_ = ActiveApproval{capture.identity, capture.epoch, capture.serial, capture.issuer,
                                 capture.source, capture.foregroundConfirmed};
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

    // Forward terminal transitions and drop the active approval:
    // a finished, cancelled or stopped take keeps no freshness
    // that a later call could replay.
    TakeResult finish() {
        const TakeResult result = coordinator_.finish();
        active_.reset();
        return result;
    }
    TakeResult cancel() {
        const TakeResult result = coordinator_.cancel();
        active_.reset();
        return result;
    }
    TakeResult stop() {
        const TakeResult result = coordinator_.stop();
        active_.reset();
        return result;
    }

private:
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

    // One fresh poll against the captured epoch and serial:
    // pure apart
    // from the poll itself, no mutation. Callers poison or
    // expire their approval on failure.
    bool pollFresh(std::uint64_t epoch, std::uint64_t serial, FreshnessError& error) const {
        const fw::Status status = session_.poll();
        if (status.phase != fw::Phase::running) {
            error = FreshnessError::not_running;
            return false;
        }
        if (status.runEpoch == 0) {
            error = FreshnessError::epoch_unknown;
            return false;
        }
        if (status.runEpoch != epoch) {
            error = FreshnessError::epoch_mismatch;
            return false;
        }
        if (status.planAccepted == 0 || status.planApplied == 0) {
            error = FreshnessError::unknown_receipt;
            return false;
        }
        if (status.planAccepted != serial || status.planApplied != serial) {
            error = FreshnessError::serial_mismatch;
            return false;
        }
        return true;
    }

    MultiTrackTakeCoordinator& coordinator_;
    fw::Session& session_;
    std::optional<ActiveApproval> active_;
};

} // namespace fw::take_freshness
