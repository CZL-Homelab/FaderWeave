// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Multitrack take coordinator: binds the local authorization gate to
// the multi-track frame core. Header-only, device-free, R&D only.
//
// The two underlying contracts are independent by design:
//   * fw::take_authorization::TakeAuthorization decides only whether
//     a take may be armed, begun and have frames accepted: local
//     foreground approval, an ordered reviewed roster, a monotonic
//     generation, and an (issuer, generation, serial) ticket. The
//     issuer distinguishes this coordinator's gate from an
//     independent one that happens to issue the same generation
//     and serial: push() and abort() compare the full ticket, so
//     a foreign ticket is rejected before any sink is touched.
//     It touches no sinks and no samples.
//   * fw::MultiTrack appends one batch per registered track for a
//     shared frame range, zero-fills muted tracks, and seals every
//     sink to the last common committed prefix on any failure. It
//     knows nothing about approval, generations or tickets.
//
// This coordinator is the only place the two meet. It owns its
// authorization gate, so no caller can arm, begin or accept around
// it. A sink is registered only after a successful arm, in exactly
// the plan's roster order; a push is written only after the frame
// shape is pre-checked against the accepted counter and the ticket
// is accepted by the gate; a take is reported complete only when
// both the frame core and the gate finish. A single-track write
// failure leaves the frame core sealed to the common prefix and
// the coordinator in an explicit failed state -- never complete.
// It opens no files, devices, threads or permissions, and is not
// wired into Recorder or any host.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>

#include "multitrack.hpp"
#include "take_authorization.hpp"

namespace fw::multitrack_take {

using take_authorization::TakeAuthorization;
using take_authorization::TakeError;
using take_authorization::TakePlan;
using take_authorization::TakeResult;
using take_authorization::TakeState;
using take_authorization::TakeTicket;
using take_authorization::TakeTrack;
using take_authorization::TrackKind;

enum class CoordinatorPhase { idle, armed, bound, running, complete, failed, cancelled };

enum class CoordinatorError {
    none,
    authorization,   // The authorization gate rejected the call.
    roster_mismatch, // Sink roster does not match the armed plan exactly.
    destination_mismatch, // Caller destination is missing or not the plan's.
    stale_generation, // Expected generation is not the armed plan's.
    sink_roster,     // Null or duplicate sink in the sink roster.
    frame_range,     // Shape / ordering / capacity of a push is invalid.
    sink,            // A sink append failed; the run is failed.
    seal,            // A sink seal failed; completion is forbidden.
    overflow,        // Producer reported an overrun; the take is failed.
    interrupted,     // Producer reported a disconnect; the take is failed.
    wrong_state,     // Call not allowed from the current phase.
};

// One sink bound to one planned track kind, in plan order.
struct SinkBinding {
    TrackKind kind = TrackKind::Programme;
    MultiTrackSink* sink = nullptr;
};

// bindSinks() outcome, in coordinator terms: the gate's TakeError
// vocabulary has no "sink roster does not match the plan" code, so
// binding reports CoordinatorError instead of inventing one.
struct BindResult {
    bool ok = false;
    CoordinatorError error = CoordinatorError::none;
};

// Why a producer aborted a running take. This is a report from
// the capture side (overrun / disconnect), not an illegal request:
// the coordinator does not decide whether the report is true, it
// only seals what was already committed and marks the take failed.
enum class AbortReason { overflow, interrupted };

struct CoordinatorStatus {
    CoordinatorPhase phase = CoordinatorPhase::idle;
    CoordinatorError error = CoordinatorError::none;
    TakeError authorizationError = TakeError::none;
    std::uint64_t issuer = 0; // This coordinator's gate issuer identity.
    std::uint64_t generation = 0; // Last issued generation; 0 = none.
    std::uint64_t nextGeneration = 1;
    // Gate-accepted frames. After a sink failure this can exceed
    // the core's common prefix (the gate approved the batch, the
    // core sealed before it); push() already reported the failure.
    std::uint64_t acceptedFrames = 0;
    // Common prefix actually sealed by the core; 0 until sealed.
    std::uint32_t committedFrames = 0;
    // The destination identifier of the armed plan, once sinks are
    // bound. Caller metadata only: it proves nothing about a real
    // file path or device permission (see bindSinks).
    std::string boundDestination;
    std::optional<TakePlan> plan; // Armed / bound / running only.
    std::optional<MultiTrackStatus> multi; // Present once sinks are bound.
    // Ordered roster actually registered by bindSinks(), retained through
    // every terminal phase until stop() resets to idle. Caller metadata
    // for readback correlation; it is not a file provenance proof.
    std::array<TakeTrack, take_authorization::kMaxTakeTracks> boundTracks{};
    std::size_t boundTrackCount = 0;
    TakeTicket ticket; // Current ticket; valid only while running.
};

inline const char* trackId(TrackKind kind) noexcept {
    switch (kind) {
        case TrackKind::Programme: return "programme";
        case TrackKind::Host: return "host";
        case TrackKind::Guest: return "guest";
    }
    return nullptr; // Unknown kind: cannot be bound.
}

class MultiTrackTakeCoordinator {
public:
    // Fixed bytes per frame for the whole take (1..kMaxBytesPerFrame).
    // An out-of-range value fails bindSinks() before any sink exists.
    explicit MultiTrackTakeCoordinator(std::uint32_t bytesPerFrame)
        : bytesPerFrame_(bytesPerFrame) {}
    // Exclusive ownership: a copy would duplicate the gate's ticket
    // state and the sink registrations, letting two coordinators
    // write the same sinks under one authorization. No copy or move.
    MultiTrackTakeCoordinator(const MultiTrackTakeCoordinator&) = delete;
    MultiTrackTakeCoordinator& operator=(const MultiTrackTakeCoordinator&) = delete;
    MultiTrackTakeCoordinator(MultiTrackTakeCoordinator&&) = delete;
    MultiTrackTakeCoordinator& operator=(MultiTrackTakeCoordinator&&) = delete;
    // Sinks are caller-owned raw pointers, exactly as in MultiTrack:
    // they must outlive this coordinator. A running take is
    // cancelled through the core here, so sinks are sealed exactly
    // once to the common prefix even if stop() is forgotten. Any
    // other phase has already sealed (finish/cancel/fail) or never
    // wrote (idle/armed/bound), so no sink is touched twice. A seal
    // failure inside a destructor cannot be reported: check
    // status() before destroying. Destroying a sink first is a
    // caller contract violation, as with MultiTrack::finish().
    ~MultiTrackTakeCoordinator() {
        if (phase_ == CoordinatorPhase::running && multi_.has_value()) multi_->cancel();
    }

    const TakeAuthorization& authorization() const noexcept { return authorization_; }
    std::uint32_t bytesPerFrame() const noexcept { return bytesPerFrame_; }

    // Non-allocating hot-path queries for the writer adapter.
    // phase() and currentTicket() read only scalars, and
    // currentPlanGeneration() reads only the armed plan's
    // generation; none copies a TakePlan or the bound destination
    // string. status() must not be called from noexcept or
    // per-block paths: its plan and destination copies can throw
    // std::bad_alloc there and terminate the writer.
    CoordinatorPhase phase() const noexcept { return phase_; }
    TakeTicket currentTicket() const noexcept {
        return phase_ == CoordinatorPhase::running ? authorization_.currentTicket()
                                                   : TakeTicket{};
    }
    std::optional<std::uint64_t> currentPlanGeneration() const noexcept {
        return authorization_.currentPlanGeneration();
    }
    std::uint64_t issuer() const noexcept { return authorization_.issuer(); }

    CoordinatorStatus status() const {
        CoordinatorStatus out;
        out.phase = phase_;
        out.error = error_;
        out.authorizationError = authorization_.status().lastError;
        out.issuer = authorization_.issuer();
        out.generation = authorization_.generation();
        out.nextGeneration = authorization_.nextGeneration();
        out.acceptedFrames = authorization_.acceptedFrames();
        if (phase_ == CoordinatorPhase::armed || phase_ == CoordinatorPhase::bound ||
            phase_ == CoordinatorPhase::running) {
            out.plan = authorization_.currentPlan();
        }
        if (multi_.has_value()) {
            out.multi = multi_->status();
            out.committedFrames = out.multi->committed;
            out.boundDestination = boundDestination_;
        }
        out.boundTrackCount = boundCount_;
        for (std::size_t i = 0; i < boundCount_; ++i)
            out.boundTracks[i] = boundKinds_[i];
        out.ticket = phase_ == CoordinatorPhase::running ? authorization_.currentTicket() : TakeTicket{};
        return out;
    }

    // Stopped -> Armed through the gate only. No MultiTrack exists
    // yet, so a rejected approval cannot reach any sink.
    TakeResult arm(const take_authorization::ArmRequest& request) {
        if (phase_ != CoordinatorPhase::idle) return {false, TakeError::wrong_state};
        const TakeResult result = authorization_.arm(request);
        if (!result.ok) return result;
        phase_ = CoordinatorPhase::armed;
        return result;
    }

    // Armed -> Bound. The caller must present, before any sink is
    // registered, the destination identifier and generation of the
    // reviewed plan; a missing/wrong destination or a stale
    // generation is refused and the gate stays Armed. The destination
    // is an opaque caller-supplied identifier only: matching it
    // proves nothing about a real file path or device authorization,
    // and this layer never opens either. The sink roster must also
    // match the plan's roster exactly: same count, same kinds in the
    // same order, non-null distinct sinks. Any mismatch leaves the
    // gate Armed and no MultiTrack (and therefore no sink) is
    // created. The per-track id handed to MultiTrack is derived
    // from the kind.
    BindResult bindSinks(std::span<const SinkBinding> bindings,
                         std::string_view expectedDestination,
                         std::uint64_t expectedGeneration) {
        if (phase_ != CoordinatorPhase::armed) return {false, CoordinatorError::wrong_state};
        const std::optional<TakePlan> plan = authorization_.armedPlan();
        if (!plan.has_value()) return {false, CoordinatorError::wrong_state};
        if (expectedGeneration != plan->generation)
            return {false, CoordinatorError::stale_generation};
        if (expectedDestination.empty() || expectedDestination != plan->destination)
            return {false, CoordinatorError::destination_mismatch};
        if (bytesPerFrame_ == 0 || bytesPerFrame_ > kMaxBytesPerFrame)
            return {false, CoordinatorError::frame_range};
        if (bindings.size() != plan->trackCount)
            return {false, CoordinatorError::roster_mismatch};
        for (std::size_t i = 0; i < bindings.size(); ++i) {
            if (!bindings[i].sink) return {false, CoordinatorError::sink_roster};
            if (!take_authorization::isValidTrackKind(bindings[i].kind) ||
                trackId(bindings[i].kind) == nullptr ||
                bindings[i].kind != plan->roster()[i].kind) {
                return {false, CoordinatorError::roster_mismatch};
            }
            for (std::size_t j = 0; j < i; ++j)
                if (bindings[j].sink == bindings[i].sink)
                    return {false, CoordinatorError::sink_roster};
        }
        MultiTrack multi(bytesPerFrame_);
        for (const SinkBinding& binding : bindings)
            if (!multi.addTrack(trackId(binding.kind), binding.sink))
                return {false, CoordinatorError::sink_roster};
        boundGeneration_ = plan->generation;
        boundDestination_ = plan->destination;
        boundKinds_ = plan->tracks;
        boundCount_ = plan->trackCount;
        multi_ = std::move(multi);
        phase_ = CoordinatorPhase::bound;
        return {true, CoordinatorError::none};
    }

    // Bound -> Running. The generation must be the one allocated by
    // the arm and bound by bindSinks(); the gate issues the ticket
    // only after that check, and the frame core starts only after
    // the gate runs.
    std::pair<TakeResult, std::optional<TakeTicket>> begin(std::uint64_t expectedGeneration) {
        if (phase_ != CoordinatorPhase::bound || !multi_.has_value())
            return {{false, TakeError::wrong_state}, std::nullopt};
        if (expectedGeneration != boundGeneration_)
            return {{false, TakeError::wrong_generation}, std::nullopt};
        const auto begun = authorization_.begin(expectedGeneration);
        if (!begun.ok) return {{begun.ok, begun.error}, std::nullopt};
        if (!multi_->begin()) {
            authorization_.fail(TakeError::fault);
            error_ = CoordinatorError::authorization;
            phase_ = CoordinatorPhase::failed;
            return {{false, TakeError::fault}, std::nullopt};
        }
        ticket_ = begun.ticket;
        error_ = CoordinatorError::none;
        phase_ = CoordinatorPhase::running;
        return {{true, TakeError::none}, ticket_};
    }

    // Running only. Pre-checks the whole batch against the accepted
    // counter before anything is written: ticket validity (issuer,
    // generation and serial, via the gate) is decided by the gate,
    // shape by this layer. A rejected push -- including one
    // carrying a foreign gate's ticket with the same generation
    // and serial -- writes no sink and moves no counter. An accepted
    // push that a sink, allocation or other fault then refuses or
    // throws fails the gate and the coordinator: the frame core
    // seals every sink once to
    // the common prefix, and the take is failed, never complete.
    TakeResult push(TakeTicket ticket, std::span<const MultiTrackFrame> frames,
                    std::uint32_t count, std::uint32_t firstFrame) {
        if (phase_ != CoordinatorPhase::running || !multi_.has_value())
            return {false, TakeError::wrong_state};
        const std::uint64_t accepted = authorization_.acceptedFrames();
        const MultiTrackStatus core = multi_->status();
        if (count == 0 || frames.size() != core.tracks ||
            firstFrame != accepted || core.accepted != accepted)
            return {false, TakeError::bad_frame_count};
        if (count > take_authorization::kMaxTakeFrames - accepted) return {false, TakeError::bad_frame_count};
        const std::size_t expected = static_cast<std::size_t>(count) * bytesPerFrame_;
        for (const MultiTrackFrame& frame : frames)
            if (frame.bytes.size() != expected) return {false, TakeError::bad_frame_count};
        const TakeResult acceptedResult = authorization_.accept(ticket, count);
        if (!acceptedResult.ok) return acceptedResult;
        bool pushed = false;
        try {
            pushed = multi_->push(frames, count, firstFrame);
        } catch (...) {
            // An exception escaping the core must not leave the gate ahead
            // of the core without sealing. Cancel seals the common prefix;
            // the take fails either way and is never complete.
            multi_->cancel();
            const MultiTrackStatus failed = multi_->status();
            error_ = failed.phase == MultiTrackPhase::failed && !failed.recovered
                         ? CoordinatorError::seal
                         : CoordinatorError::sink;
            authorization_.fail(TakeError::fault);
            ticket_ = TakeTicket{};
            phase_ = CoordinatorPhase::failed;
            return {false, TakeError::fault};
        }
        if (pushed) return {true, TakeError::none};
        // The core refused or failed. If it is somehow still open, seal to
        // the common prefix before failing the gate and the take.
        MultiTrackStatus failed = multi_->status();
        if (failed.phase == MultiTrackPhase::running || failed.phase == MultiTrackPhase::draining) {
            multi_->cancel();
            failed = multi_->status();
        }
        error_ = failed.reason == MultiTrackError::capacity
                     ? CoordinatorError::frame_range
                     : (failed.phase == MultiTrackPhase::failed && !failed.recovered
                            ? CoordinatorError::seal
                            : CoordinatorError::sink);
        authorization_.fail(failed.reason == MultiTrackError::capacity
                                ? TakeError::bad_frame_count : TakeError::fault);
        ticket_ = TakeTicket{};
        phase_ = CoordinatorPhase::failed;
        return {false, failed.reason == MultiTrackError::capacity
                           ? TakeError::bad_frame_count : TakeError::fault};
    }

    // Running -> Complete only when the frame core completes (all
    // tracks aligned, every seal succeeded), the gate's accepted
    // count equals what the core actually committed, and the gate
    // finishes. Any mismatch, seal failure or allocation failure
    // fails the gate and reports failed, never complete.
    TakeResult finish() {
        if (phase_ != CoordinatorPhase::running || !multi_.has_value())
            return {false, TakeError::wrong_state};
        multi_->finish();
        const MultiTrackStatus core = multi_->status();
        const bool coreComplete = core.phase == MultiTrackPhase::complete && core.recovered &&
                                  core.committed == core.accepted &&
                                  static_cast<std::uint64_t>(core.accepted) ==
                                      authorization_.acceptedFrames();
        if (coreComplete) {
            const TakeResult result = authorization_.finish();
            if (!result.ok) { // Unreachable while phases stay in lockstep.
                error_ = CoordinatorError::authorization;
                phase_ = CoordinatorPhase::failed;
                return result;
            }
            ticket_ = TakeTicket{};
            error_ = CoordinatorError::none;
            phase_ = CoordinatorPhase::complete;
            return result;
        }
        // A core-complete phase with a differing gate count is a false
        // completion (e.g. gate accepted frames the core never committed).
        // Treat it like a sink/data-loss failure and fail the gate.
        error_ = core.phase == MultiTrackPhase::complete
                     ? CoordinatorError::sink
                     : (core.recovered ? CoordinatorError::sink : CoordinatorError::seal);
        authorization_.fail(TakeError::fault);
        ticket_ = TakeTicket{};
        phase_ = CoordinatorPhase::failed;
        return {false, TakeError::fault};
    }

    // Running -> Cancelled. Seals every sink exactly once through
    // the core, then stops the gate. A seal failure fails instead.
    TakeResult cancel() {
        if (phase_ != CoordinatorPhase::running || !multi_.has_value())
            return {false, TakeError::wrong_state};
        multi_->cancel();
        ticket_ = TakeTicket{};
        if (multi_->status().phase == MultiTrackPhase::cancelled) {
            authorization_.stop();
            error_ = CoordinatorError::none;
            phase_ = CoordinatorPhase::cancelled;
            return {true, TakeError::none};
        }
        error_ = CoordinatorError::seal;
        authorization_.fail(TakeError::fault);
        phase_ = CoordinatorPhase::failed;
        return {false, TakeError::fault};
    }

    // Any phase -> idle, but a running take is first cancelled
    // through the frame core so every sink is sealed exactly once
    // to the common prefix. If that seal fails, the coordinator
    // stays failed with the core retained, so status() still
    // shows committed/recovered; a second stop() then confirms
    // the reset without sealing again. Armed/bound takes never
    // wrote, so their core is dropped unsealed (MultiTrack::cancel
    // from idle seals nothing). Idempotent from idle.
    TakeResult stop() {
        if (phase_ == CoordinatorPhase::running) {
            if (!multi_.has_value()) {
                resetToIdle();
                return {true, TakeError::none};
            }
            multi_->cancel();
            if (multi_->status().phase == MultiTrackPhase::cancelled) {
                resetToIdle();
                return {true, TakeError::none};
            }
            // Seal failed: keep the core and the gate's failed
            // state as recovery evidence; do not report success.
            error_ = CoordinatorError::seal;
            authorization_.fail(TakeError::fault);
            ticket_ = TakeTicket{};
            phase_ = CoordinatorPhase::failed;
            return {false, TakeError::fault};
        }
        resetToIdle();
        return {true, TakeError::none};
    }

    // Running only, with the current (issuer, generation, serial)
    // ticket. A foreign ticket, even with the same generation and
    // serial, is rejected before anything is sealed. The producer reports
    // an overrun or a disconnect; unlike an illegal push (rejected,
    // run survives), an accepted abort seals every sink exactly
    // once through the core to the common prefix committed so far
    // and fails the take -- never complete. A stale ticket, or a
    // call from any other phase, changes nothing. A seal failure
    // keeps the core and the failed state as recovery evidence
    // (error stays seal, committed prefix retained), exactly as
    // in cancel()/stop(). The gate is failed, not stopped, so the
    // failure is distinguishable from a clean cancel.
    TakeResult abort(TakeTicket ticket, AbortReason reason) {
        if (phase_ != CoordinatorPhase::running || !multi_.has_value())
            return {false, TakeError::wrong_state};
        if (ticket != authorization_.currentTicket())
            return {false, TakeError::stale_ticket};
        multi_->cancel();
        ticket_ = TakeTicket{};
        if (multi_->status().phase == MultiTrackPhase::cancelled) {
            authorization_.fail(TakeError::fault);
            error_ = reason == AbortReason::overflow ? CoordinatorError::overflow
                                                     : CoordinatorError::interrupted;
            phase_ = CoordinatorPhase::failed;
            return {false, TakeError::fault};
        }
        error_ = CoordinatorError::seal;
        authorization_.fail(TakeError::fault);
        phase_ = CoordinatorPhase::failed;
        return {false, TakeError::fault};
    }

    // Running only, by planned kind. Mute is a frame-core concern:
    // the muted track receives zero bytes of identical length from
    // the next batch boundary and every other track is unaffected.
    bool setMuted(TrackKind kind, bool muted) {
        if (phase_ != CoordinatorPhase::running || !multi_.has_value()) return false;
        for (std::size_t i = 0; i < boundCount_; ++i)
            if (boundKinds_[i].kind == kind) {
                multi_->setMuted(i, muted);
                return true;
            }
        return false;
    }

private:
    TakeAuthorization authorization_;
    std::uint32_t bytesPerFrame_;
    std::optional<MultiTrack> multi_;
    std::array<TakeTrack, take_authorization::kMaxTakeTracks> boundKinds_{};
    std::size_t boundCount_ = 0;
    std::uint64_t boundGeneration_ = 0;
    std::string boundDestination_;
    TakeTicket ticket_{};
    CoordinatorPhase phase_ = CoordinatorPhase::idle;
    CoordinatorError error_ = CoordinatorError::none;

    // Drop the frame core and the binding, stop the gate and go
    // idle. Callers must seal a running core first; this helper
    // itself never seals.
    void resetToIdle() {
        authorization_.stop();
        multi_.reset();
        ticket_ = TakeTicket{};
        boundGeneration_ = 0;
        boundDestination_ = {};
        boundKinds_ = {};
        boundCount_ = 0;
        error_ = CoordinatorError::none;
        phase_ = CoordinatorPhase::idle;
    }
};

} // namespace fw::multitrack_take
