// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
//
// Matrix shadow session: the single-owner caller boundary above
// fw::sparse_shadow::convertShadow and fw::sparse_publish::BlockPublisher.
//
// R&D only. This header is NOT production wiring: it opens no devices,
// files, timers, threads or network, is linked into no host, and
// changes neither convertShadow's, SessionGate's nor BlockPublisher's
// public API. It opens no audio path of its own; render() only
// forwards to the privately owned BlockPublisher. A shadow snapshot is
// a configuration projection, not verified sound at a receiving end;
// the live Mixer remains the audio authority.
//
// Why this layer exists (and what it deliberately does not redo):
//   convertShadow() alone is stateless, and BlockPublisher::bind()
//   takes an already-converted SparseState. Between them there is a
//   gap this session closes, and only this gap:
//     * It requires an explicit external roster on every bind.
//       convertShadow() treats ExternalRosterIdentity as optional;
//       a session that might address channels by external id must
//       not silently fall back to non-persistent local ids. A
//       request without externalIdentity is rejected here, before
//       any conversion, and consumes its version (see below).
//     * It owns one external control high-water mark, recorded
//       BEFORE conversion, so a new trusted proposal whose Matrix
//       no longer converts still consumes its version and fails
//       closed. Forwarding only successful conversions to the
//       publisher would leave the old binding (and its ticket)
//       publishable after the very proposal that should have
//       revoked it -- the gap SessionGate already closes for
//       install failures, now closed one layer up for conversion
//       failures. The same fail-closed rule covers a resource
//       failure (bad_alloc or any other exception) escaping
//       either fallible stage, convertShadow() or
//       BlockPublisher::bind(): bind() contains it, reports the
//       structured SessionError::allocation, and clears the old
//       binding and snapshot -- the high-water mark, already
//       recorded, still consumes the version.
//     * It keeps the ShadowResult of the current binding only, so
//       external <-> local lookups resolve against the snapshot
//       that was actually bound. Any failure drops that snapshot
//       together with the publisher binding: an old snapshot's
//       external ids and local ids are never resolved, reused or
//       published again until a new, higher-version bind succeeds.
//
// Authority: external control versions, as in SessionGate.
//
//   * The single owner assigns every bind an explicit, strictly
//     increasing controlVersion starting above zero. The session
//     keeps only the high-water mark of trusted versions it has
//     seen (highestControlVersion()). A bind is a new epoch only
//     when its version is strictly greater than that mark.
//     Version 0 (the default/unset value) and equal (duplicate) or
//     lower (stale/delayed) versions are rejected with
//     stale_control, unbind the publisher and clear the snapshot
//     without converting anything. A replay or unversioned command
//     can therefore never re-authorise a superseded roster, no
//     matter which Matrix it carries.
//   * The mark is recorded BEFORE conversion and publisher bind,
//     so every trusted new-version attempt -- missing roster,
//     conversion failure, publisher shape failure or invalid
//     plan -- permanently consumes its version. Recovery is a new
//     command with a strictly greater version, never a retry at
//     the same version. The session mark may therefore run ahead
//     of the gate's mark (which only advances when a bind reaches
//     SessionGate); that is safe because the session never forwards
//     a version at or below its own mark.
//   * TrustedControl is a label, not authentication, exactly as in
//     SessionGate. A non-trusted source is not a control proposal
//     at all: it changes nothing -- no revocation, no unbind, no
//     high-water movement, no conversion. Only a trusted-source
//     proposal can revoke, and every trusted proposal that is not
//     a successful new-version bind fails closed (unbound, no
//     snapshot, no publish).
//   * SparseState::revision() and ShadowResult local ids play no
//     part in authorisation. Local ids are reassigned from scratch
//     by every conversion; external ids resolve only against the
//     current snapshot (see the lookup methods).
//
// Single-owner / non-concurrency constraint, inherited from
// SessionGate and BlockPublisher: exactly one control owner calls
// bind() / unbind() and assigns control versions; render() must not
// run concurrently with bind(), unbind() or another render(). No
// locks, atomics or I/O are added here.
#include "audio/sparse_block_publisher.hpp" // fw::sparse_publish::BlockPublisher
#include "audio/sparse_matrix_shadow.hpp"   // fw::sparse_shadow::convertShadow
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace fw::sparse_shadow_session {

enum class SessionError : unsigned {
    none,
    unknown_source,            // Source is not TrustedControl; nothing changed.
    stale_control,             // controlVersion <= session high-water mark.
    missing_external_identity, // Trusted new version without an explicit roster.
    conversion,                // convertShadow() rejected the request.
    publisher,                 // BlockPublisher::bind() rejected the converted state.
    allocation,                // A fallible stage (convertShadow() or
                               // BlockPublisher::bind()) threw, e.g.
                               // std::bad_alloc. High-water mark
                               // retained; binding and snapshot dropped.
};

struct SessionBindResult {
    bool ok = false;
    SessionError error = SessionError::none;
    // Meaningful only when error == SessionError::conversion.
    fw::sparse_shadow::ShadowError shadowError = fw::sparse_shadow::ShadowError::none;
    // Meaningful only when error == SessionError::publisher and the
    // publisher reached the gate; GateError::none for a publisher
    // shape failure (no gate submission). Mirrors BindResult.
    fw::sparse_gate::GateError gateError = fw::sparse_gate::GateError::none;
    std::uint64_t controlVersion = 0;        // Version presented in this call.
    std::uint64_t highestControlVersion = 0; // Session high-water mark after this call.
    bool operator==(const SessionBindResult&) const = default;
};

class MatrixShadowSession {
public:
    // Owner-bound ticket of the current binding, issued by the private
    // publisher. render() accepts only this exact ticket; a ticket from
    // before a same-owner rebind, unbind or failed proposal, or from
    // another session (same version, different owner), publishes
    // nothing. Local ids alone are not binding authority: every
    // conversion reassigns them, so two snapshots can share local ids
    // while naming a different external roster.
    using Ticket = fw::sparse_publish::BlockPublisher::Ticket;

    MatrixShadowSession() = default;
    MatrixShadowSession(const MatrixShadowSession&) = delete;
    MatrixShadowSession& operator=(const MatrixShadowSession&) = delete;
    MatrixShadowSession(MatrixShadowSession&&) = delete;
    MatrixShadowSession& operator=(MatrixShadowSession&&) = delete;

    // Session high-water mark: highest trusted controlVersion seen
    // (0 before any trusted proposal). Never decreases; a strictly
    // greater version is required for a new bind epoch, so version 0
    // is stale even before any bind.
    std::uint64_t highestControlVersion() const noexcept { return highestControlVersion_; }

    // True only while a snapshot is bound and its publisher binding
    // is in force. Any trusted failure unbinds, so this is false
    // whenever render() would report unbound.
    bool bound() const noexcept { return current_.has_value() && publisher_.bound(); }
    // Publishable authorisation: bound, with the underlying gate
    // ticket still current. False after any trusted failure, even
    // though publisher_.unbind() alone leaves the gate ticket
    // untouched -- render() is blocked by the missing binding.
    bool authorized() const noexcept { return bound() && publisher_.authorized(); }
    std::size_t frames() const noexcept { return publisher_.frames(); }
    // Owner-bound ticket of the current binding; invalid when unbound.
    Ticket currentTicket() const noexcept { return publisher_.currentTicket(); }
    // Local ids of the current binding, in roster order (empty when
    // unbound). These are this snapshot's ids only; see the lookup
    // methods for external addressing.
    std::span<const std::uint32_t> inputIds() const noexcept { return publisher_.inputIds(); }
    std::span<const std::uint32_t> outputIds() const noexcept { return publisher_.outputIds(); }

    // The ShadowResult of the current binding, for snapshot-scoped
    // lookups. Nullptr when unbound: after a failure the previous
    // snapshot is gone and must not be consulted again.
    const fw::sparse_shadow::ShadowResult* currentSnapshot() const noexcept {
        return current_.has_value() ? &*current_ : nullptr;
    }

    // Snapshot-scoped external <-> local lookups against the current
    // binding only. Nullopt when unbound, when the current snapshot
    // has no such id, or for a zero id -- never resolved against a
    // superseded snapshot, even if the same external id later names
    // a different local id.
    std::optional<std::uint32_t> localInputIdFor(std::uint32_t externalId) const noexcept {
        return current_ ? fw::sparse_shadow::localInputIdFor(*current_, externalId)
                        : std::nullopt;
    }
    std::optional<std::uint32_t> externalInputIdFor(std::uint32_t localId) const noexcept {
        return current_ ? fw::sparse_shadow::externalInputIdFor(*current_, localId)
                        : std::nullopt;
    }
    std::optional<std::uint32_t> localOutputIdFor(std::uint32_t externalId) const noexcept {
        return current_ ? fw::sparse_shadow::localOutputIdFor(*current_, externalId)
                        : std::nullopt;
    }
    std::optional<std::uint32_t> externalOutputIdFor(std::uint32_t localId) const noexcept {
        return current_ ? fw::sparse_shadow::externalOutputIdFor(*current_, localId)
                        : std::nullopt;
    }

    // Control path: convert `request` (which MUST carry an explicit
    // externalIdentity) and, only on a trusted, strictly newer
    // controlVersion and a successful conversion, bind the result
    // through the owned BlockPublisher at `frames` frames.
    //
    // Order matters. A non-trusted source returns unknown_source
    // with no state change. A stale trusted version fails closed:
    // publisher unbound, snapshot cleared, no conversion. A new
    // trusted version advances the high-water mark first, then any
    // missing-roster, conversion, publisher or allocation failure
    // also fails closed (unbound, no snapshot) and consumes the
    // version. The two fallible stages (convertShadow() and
    // BlockPublisher::bind()) are each guarded: an exception such
    // as std::bad_alloc is caught, the previous binding and
    // snapshot are cleared via failClosed(), and the structured
    // allocation error is returned instead of propagating -- so
    // the old snapshot can never be published after a proposal
    // that should have revoked it, even when the high-water mark
    // has already moved. Only a fully successful bind stores the
    // new ShadowResult as the current snapshot.
    SessionBindResult bind(const fw::sparse_shadow::ShadowRequest& request,
                           std::uint64_t controlVersion,
                           std::size_t frames,
                           fw::sparse_gate::ControlSource source =
                               fw::sparse_gate::ControlSource::TrustedControl) {
        if (!fw::sparse_gate::isTrustedSource(source)) {
            return SessionBindResult{false, SessionError::unknown_source,
                                     fw::sparse_shadow::ShadowError::none,
                                     fw::sparse_gate::GateError::none,
                                     controlVersion, highestControlVersion_};
        }
        if (controlVersion <= highestControlVersion_) {
            // Unversioned/old/duplicate command: fail closed without
            // converting.
            failClosed();
            return SessionBindResult{false, SessionError::stale_control,
                                     fw::sparse_shadow::ShadowError::none,
                                     fw::sparse_gate::GateError::none,
                                     controlVersion, highestControlVersion_};
        }
        // New trusted epoch: record the mark before any work, so a
        // failure below still consumes this version.
        highestControlVersion_ = controlVersion;
        if (!request.externalIdentity.has_value()) {
            failClosed();
            return SessionBindResult{false, SessionError::missing_external_identity,
                                     fw::sparse_shadow::ShadowError::none,
                                     fw::sparse_gate::GateError::none,
                                     controlVersion, highestControlVersion_};
        }
        // Stage 1 -- conversion. convertShadow() allocates (the
        // send-request vector, admission storage); a bad_alloc
        // there must not escape with the old binding still in
        // force. Contain it, fail closed, and report the
        // structured allocation error; the high-water mark above
        // has already consumed this version.
        fw::sparse_shadow::ShadowResult converted;
        try {
            converted = fw::sparse_shadow::convertShadow(request);
        } catch (...) {
            failClosed();
            return SessionBindResult{false, SessionError::allocation,
                                     fw::sparse_shadow::ShadowError::none,
                                     fw::sparse_gate::GateError::none,
                                     controlVersion, highestControlVersion_};
        }
        if (!converted.ok) {
            failClosed();
            return SessionBindResult{false, SessionError::conversion, converted.error,
                                     fw::sparse_gate::GateError::none,
                                     controlVersion, highestControlVersion_};
        }
        // Stage 2 -- publisher bind and snapshot commit.
        // BlockPublisher::bind() allocates in extractRoster() and
        // adoptShape() (the latter after the gate has accepted the
        // new plan, leaving the publisher mid-shape-change), so a
        // bad_alloc there must be contained the same way: unbind
        // and clear the snapshot before reporting, never leave the
        // previous binding publishable. The commit is inside the
        // guard for the same reason.
        fw::sparse_publish::BindResult bound;
        try {
            bound = publisher_.bind(converted.state, controlVersion, frames, source);
            if (!bound.ok) {
                current_.reset(); // Publisher already unbound itself.
                return SessionBindResult{false, SessionError::publisher,
                                         fw::sparse_shadow::ShadowError::none, bound.error,
                                         controlVersion, highestControlVersion_};
            }
            current_ = std::move(converted);
        } catch (...) {
            failClosed();
            return SessionBindResult{false, SessionError::allocation,
                                     fw::sparse_shadow::ShadowError::none,
                                     fw::sparse_gate::GateError::none,
                                     controlVersion, highestControlVersion_};
        }
        return SessionBindResult{true, SessionError::none,
                                 fw::sparse_shadow::ShadowError::none,
                                 fw::sparse_gate::GateError::none,
                                 controlVersion, highestControlVersion_};
    }

    // Drop the binding and the current snapshot. Mirrors
    // BlockPublisher::unbind(): the gate is untouched and no version
    // is consumed, so a later bind needs only a version above the
    // existing high-water mark.
    void unbind() noexcept {
        publisher_.unbind();
        current_.reset();
    }

    // Block path: forward to the owned publisher with the expected
    // owner-bound binding ticket. Unbound (never bound, or failed
    // closed since) publishes nothing and calls no sink; a stale,
    // foreign or unbind/late ticket is rejected by the publisher and
    // publishes nothing; the current ticket publishes exactly as
    // BlockPublisher does, including synthesised silence for a newly
    // bound stopped or muted snapshot.
    fw::sparse_publish::PublishResult render(
        const Ticket& expectedTicket,
        std::span<const fw::sparse_exec::ConstChannelBlock> inputs,
        fw::sparse_publish::BlockSink& sink) noexcept {
        return publisher_.render(expectedTicket, inputs, sink);
    }

private:
    // Fail-closed teardown for trusted proposals: no binding, no
    // snapshot, hence no lookup and no publish until a new-version
    // bind succeeds.
    void failClosed() noexcept {
        publisher_.unbind();
        current_.reset();
    }

    fw::sparse_publish::BlockPublisher publisher_; // Sole instance; never exposed.
    std::optional<fw::sparse_shadow::ShadowResult> current_; // Current binding only.
    std::uint64_t highestControlVersion_ = 0; // External control high-water mark.
};

} // namespace fw::sparse_shadow_session
