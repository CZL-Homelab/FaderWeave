// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Writer consumer adapter: the only place MultiTrackStaging and
// MultiTrackTakeCoordinator meet. Header-only, device-free and
// R&D only; it opens no files, devices or threads, writes no sink
// directly, and is not wired into Recorder or any host.
//
// Staging owns the bounded producer -> writer ring and its
// request/ack abort handshake; the coordinator owns authorization,
// ticket validation and sink sealing. This adapter is the single
// writer (consumer) side of that handshake:
//
//   * bind() verifies the current ticket against the coordinator,
//     the staging issuer/generation and bound ticket serial, and
//     the plan roster, and freezes the track-kind order for the
//     take. It accepts no ticket the coordinator has not already
//     issued for a running take, and no staging bound by a
//     different gate that merely shares a generation and serial:
//     the issuer must match on both sides.
//   * pumpOnce() dequeues at most one StagedBlockView, applies its
//     per-block mute snapshot (by planned kind, before the push,
//     so the frame core zeroes that track from this batch) and
//     pushes the block in ring order with the bound ticket. A
//     staging overflow is surfaced as an abort request, never
//     pushed past a frame gap. That result is not retryable: error()
//     records overflow immediately and only the abort handshake may
//     complete it; pumpOnce()/drainAndFinish() never finish or
//     silently fill frames.
//   * drainAndFinish() calls staging.beginDrain() first (a consumer-
//     side drain that never acknowledges producer quiescence),
//     drains every remaining block, and calls coordinator.finish()
//     only after the ring itself reports closed. A push failure, an
//     abort or a non-closed ring never reaches finish().
//   * Abort goes through the staging ack: requestAbort() only
//     requests; completeAbort() finalizes the staging abort and
//     only then calls coordinator.abort(), which seals every
//     sink to the common prefix committed before the abort and
//     fails the take. Until the producer quiesces, the
//     coordinator is untouched and pending blocks are retained.
//     The same request/ack close is entered from WriterPhase::failed
//     after a push failure: the adapter stays failed with the
//     first failure preserved, and completeAbort() finalizes the
//     staging handshake only -- coordinator.abort() runs only if
//     the coordinator is still running, so a core that already
//     sealed the common prefix is never sealed a second time.
//     The writer thread alone calls requestAbort()/completeAbort();
//     the producer acks by producerStop(), stopDrain() or a
//     refused tryEnqueue() under the request. The writer never
//     calls the producer-only stopDrain(), so it cannot acknowledge
//     its own abort handshake. Both calls use the bound ticket only;
//     an old or foreign ticket is never accepted, and
//     completeAbort() never implies a request.
//
//     Every dequeue, sink mutation and finish is preceded by a
//     current-ticket check against the coordinator and staging
//     (running coordinator with this exact ticket; staging bound to
//     the same generation and serial), so a stale adapter cannot
//     consume a block, change mute state or finish a newer take.
//
// Writer-thread only: bind(), pumpOnce(), drainAndFinish() and the
// abort calls run on the single consumer thread. phase()/error()/
// ticket() are writer-thread or quiescent reads. The staging ring
// allocates nothing after construction and the adapter adds no
// locks or heap allocation of its own, but MultiTrack::push may
// allocate zero-fill storage for a muted batch (audio/multitrack.cpp);
// this is not a lock-free or hard-realtime claim.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "multitrack.hpp"
#include "multitrack_staging.hpp"
#include "multitrack_take.hpp"
#include "take_authorization.hpp"

namespace fw::multitrack_writer {

using multitrack_staging::MultiTrackStaging;
using multitrack_staging::StagedBlockView;
using multitrack_staging::StagingAbortReason;
using multitrack_staging::StagingPhase;
using multitrack_take::AbortReason;
using multitrack_take::CoordinatorPhase;
using multitrack_take::MultiTrackTakeCoordinator;
using take_authorization::TakeError;
using take_authorization::TakeResult;
using take_authorization::TakeTicket;
using take_authorization::TrackKind;

enum class WriterPhase { idle, bound, finished, failed, aborted };

enum class WriterError {
    none,
    wrong_state,   // Adapter, staging or coordinator not in a phase this call allows.
    stale_ticket,  // Ticket is not the coordinator's current ticket.
    staging,       // Staging reported a shape, generation or bounds problem.
    coordinator,   // Coordinator rejected the call for another reason.
    frame_range,   // Block shape or frame order the coordinator refused.
    sink,          // A sink append failed; the core already sealed the common prefix.
    seal,          // A sink seal failed during finish/abort; no completion claimed.
    overflow,      // Staging overflowed; the take must abort, never finish.
    interrupted,   // Producer reported a disconnect; abort via the staging ack.
};

struct WriterResult {
    bool ok = false;
    WriterError error = WriterError::none;
    bool hadBlock = false; // pumpOnce() only: a block was dequeued and pushed.
};

inline WriterResult writerOk(bool hadBlock = false) {
    return WriterResult{true, WriterError::none, hadBlock};
}
inline WriterResult writerFail(WriterError error, bool hadBlock = false) {
    return WriterResult{false, error, hadBlock};
}

inline AbortReason toAbortReason(StagingAbortReason reason) noexcept {
    return reason == StagingAbortReason::overflow ? AbortReason::overflow
                                                  : AbortReason::interrupted;
}

class StagingWriterAdapter {
public:
    // References only: staging and coordinator (and their sinks)
    // are caller-owned and must outlive the adapter. No copy or
    // move: a second adapter over the same ring/coordinator would
    // race the writer and could finish or abort a take twice.
    StagingWriterAdapter(MultiTrackStaging& staging, MultiTrackTakeCoordinator& coordinator)
        : staging_(staging), coordinator_(coordinator) {}
    StagingWriterAdapter(const StagingWriterAdapter&) = delete;
    StagingWriterAdapter& operator=(const StagingWriterAdapter&) = delete;
    StagingWriterAdapter(StagingWriterAdapter&&) = delete;
    StagingWriterAdapter& operator=(StagingWriterAdapter&&) = delete;

    WriterPhase phase() const noexcept { return phase_; }
    WriterError error() const noexcept { return error_; }
    // Valid only while bound; empty otherwise.
    TakeTicket ticket() const noexcept { return phase_ == WriterPhase::bound ? ticket_ : TakeTicket{}; }

    // Verify and bind one running take. The coordinator must
    // already be running with this exact ticket, the staging must
    // be open (or already draining) on the same generation, and
    // the byte/track geometry must match the armed plan. Freezes
    // the planned kind order used to translate view.muted[] into
    // coordinator.setMuted() calls. Returns false with no state
    // change on any mismatch.
    bool bind(TakeTicket ticket) {
        if (phase_ != WriterPhase::idle) return false; // Preserve terminal diagnostics.
        if (!ticket.valid()) return fail(WriterError::wrong_state);
        const auto coordStatus = coordinator_.status();
        if (coordStatus.phase != CoordinatorPhase::running || coordStatus.ticket != ticket)
            return fail(WriterError::stale_ticket);
        const auto stagingStatus = staging_.status();
        if (stagingStatus.phase != StagingPhase::open && stagingStatus.phase != StagingPhase::draining)
            return fail(WriterError::wrong_state);
        if (!coordStatus.plan.has_value() || coordStatus.plan->generation != ticket.generation ||
            stagingStatus.generation != ticket.generation ||
            stagingStatus.boundSerial != ticket.serial ||
            stagingStatus.boundIssuer != ticket.issuer ||
            coordStatus.issuer != ticket.issuer)
            return fail(WriterError::stale_ticket);
        if (stagingStatus.abortRequested || stagingStatus.abortReason.has_value())
            return fail(WriterError::wrong_state);
        if (stagingStatus.overflowed) return fail(WriterError::overflow);
        if (staging_.bytesPerFrame() != coordinator_.bytesPerFrame() ||
            staging_.trackCount() != coordStatus.plan->trackCount ||
            coordStatus.plan->trackCount == 0 || coordStatus.plan->trackCount > kMaxMultiTracks)
            return fail(WriterError::staging);
        for (std::size_t i = 0; i < coordStatus.plan->trackCount; ++i) {
            if (!take_authorization::isValidTrackKind(coordStatus.plan->tracks[i].kind))
                return fail(WriterError::staging);
            kinds_[i] = coordStatus.plan->tracks[i].kind;
        }
        trackCount_ = coordStatus.plan->trackCount;
        ticket_ = ticket;
        error_ = WriterError::none;
        phase_ = WriterPhase::bound;
        return true;
    }

    // Dequeue at most one block and push it. No block in an open
    // ring is a successful no-op (hadBlock=false); a block in a
    // draining ring is pushed like any other, and the ring closes
    // itself when its last block leaves. On a staging overflow the
    // block is not pushed and an abort is requested (ack still
    // owed); on a coordinator push failure the adapter fails and
    // never finishes the take.
    WriterResult pumpOnce() {
        if (phase_ != WriterPhase::bound) return writerFail(WriterError::wrong_state);
        const WriterError active = activeTicketError();
        if (active != WriterError::none) return failResult(active, false);
        if (staging_.status().overflowed) return handleOverflow();
        StagedBlockView view;
        if (!staging_.tryDequeue(view)) {
            const StagingPhase phase = staging_.status().phase;
            if (phase == StagingPhase::aborting || phase == StagingPhase::aborted)
                return writerFail(WriterError::wrong_state);
            // Empty open/draining ring: draining empty closes the
            // ring inside tryDequeue(), so this is just "nothing
            // right now" -- drainAndFinish() re-checks closed.
            return writerOk();
        }
        // Re-check before any sink/mute mutation: overflow may have
        // landed while the block was dequeued and closed the ring.
        if (staging_.status().overflowed) return handleOverflow();
        return pushView(view);
    }

    // beginDrain() first (consumer-side, never acknowledges producer
    // quiescence), then drain every remaining block, then finish()
    // only when the genuine producer ack is visible, the ring is
    // closed and empty, and every push succeeded. While the producer
    // has not acknowledged a drain, this returns wrong_state without
    // sealing so the writer can retry once the producer has stopped.
    // Any push failure or abort leaves finish() uncalled.
    WriterResult drainAndFinish() {
        if (phase_ != WriterPhase::bound) return writerFail(WriterError::wrong_state);
        const WriterError active = activeTicketError();
        if (active != WriterError::none) return failResult(active, false);
        if (staging_.status().overflowed) return handleOverflow();
        if (!staging_.beginDrain()) {
            const StagingPhase phase = staging_.status().phase;
            if (phase == StagingPhase::aborting || phase == StagingPhase::aborted)
                return writerFail(WriterError::wrong_state);
            if (phase != StagingPhase::closed) return writerFail(WriterError::wrong_state);
            // Already closed (drained earlier): fall through to finish().
        }
        for (;;) {
            const WriterError current = activeTicketError();
            if (current != WriterError::none) return failResult(current, false);
            StagedBlockView view;
            if (!staging_.tryDequeue(view)) break;
            if (staging_.status().overflowed) return handleOverflow();
            WriterResult pushed = pushView(view);
            if (!pushed.ok) return pushed;
        }
        const auto drained = staging_.status();
        if (drained.overflowed) return handleOverflow();
        if (drained.phase != StagingPhase::closed || !drained.producerQuiesced ||
            drained.pending != 0)
            return writerFail(WriterError::wrong_state);
        const WriterError beforeFinish = activeTicketError();
        if (beforeFinish != WriterError::none) return failResult(beforeFinish, false);
        const TakeResult finished = coordinator_.finish();
        if (finished.ok && coordinator_.status().phase == CoordinatorPhase::complete) {
            error_ = WriterError::none;
            phase_ = WriterPhase::finished;
            return writerOk();
        }
        error_ = coordinator_.status().error == multitrack_take::CoordinatorError::seal
                     ? WriterError::seal
                     : WriterError::sink;
        phase_ = WriterPhase::failed;
        return writerFail(error_);
    }

    // Abort phase 1 (writer side): request only. Discards nothing
    // and touches no sink until the producer quiesces and
    // completeAbort() runs. Entered from bound, and from failed
    // to close the staging ring after a push failure left it
    // open. Returns false with no adapter state change when the
    // adapter is idle, finished or already aborted, when the
    // staging abort already completed, or when the staging
    // refuses the request (stale bound ticket or terminal
    // phase); the first successful reason is frozen, as in the
    // staging itself, and a request from failed leaves the
    // first failure (phase_/error_) untouched.
    bool requestAbort(StagingAbortReason reason) {
        if ((phase_ != WriterPhase::bound && phase_ != WriterPhase::failed) || abortCompleted_)
            return false;
        if (!staging_.requestAbort(ticket_, reason)) return false;
        if (!abortReason_.has_value()) abortReason_ = reason;
        return true;
    }

    // Abort phase 2: finalize only after the producer ack. If the
    // staging abort cannot complete, the coordinator is untouched
    // and the take is still running. Once the staging abort is
    // sealed, coordinator.abort() seals every sink to the common
    // prefix committed before the abort and fails the take; that
    // failed coordinator state -- not a successful TakeResult --
    // is the success criterion here.
    //
    // From failed (a push failure already set phase_/error_), the
    // same staging handshake closes the ring, but the coordinator
    // is aborted only if it is still running. A coordinator the
    // failed push already sealed -- or one stopped by another
    // owner -- is left exactly as it is: no second seal, and
    // phase_ stays failed with the first failure preserved. A
    // successful cleanup from failed therefore returns ok while
    // phase_ remains failed.
    WriterResult completeAbort() {
        if ((phase_ != WriterPhase::bound && phase_ != WriterPhase::failed) || abortCompleted_)
            return writerFail(WriterError::wrong_state);
        if (!staging_.completeAbort(ticket_)) return writerFail(WriterError::wrong_state);
        abortCompleted_ = true;
        if (phase_ == WriterPhase::failed) {
            if (coordinator_.status().phase != CoordinatorPhase::running) {
                // Already terminal (sealed by the failed push, or
                // stopped elsewhere): staging is closed, nothing
                // more may be written or sealed.
                return writerOk();
            }
            const std::optional<StagingAbortReason> frozen = staging_.status().abortReason;
            if (!frozen.has_value() && !abortReason_.has_value())
                return writerFail(WriterError::wrong_state);
            const StagingAbortReason reason = frozen.has_value() ? *frozen : *abortReason_;
            (void)coordinator_.abort(ticket_, toAbortReason(reason));
            return coordinator_.status().phase == CoordinatorPhase::failed
                       ? writerOk()
                       : writerFail(WriterError::wrong_state);
        }
        const std::optional<StagingAbortReason> frozen = staging_.status().abortReason;
        // The staging reason is authoritative when present. Under
        // the sole-writer contract requestAbort() above always
        // recorded it; if neither source knows the reason, do not
        // guess one for the coordinator's failure record.
        if (!frozen.has_value() && !abortReason_.has_value())
            return writerFail(WriterError::wrong_state);
        const StagingAbortReason reason = frozen.has_value() ? *frozen : *abortReason_;
        (void)coordinator_.abort(ticket_, toAbortReason(reason));
        const auto status = coordinator_.status();
        if (status.phase == CoordinatorPhase::failed &&
            (status.error == multitrack_take::CoordinatorError::overflow ||
             status.error == multitrack_take::CoordinatorError::interrupted)) {
            error_ = reason == StagingAbortReason::overflow ? WriterError::overflow
                                                            : WriterError::interrupted;
            phase_ = WriterPhase::aborted;
            return writerOk();
        }
        if (status.phase == CoordinatorPhase::failed) {
            error_ = WriterError::seal;
            phase_ = WriterPhase::failed;
            return writerFail(WriterError::seal);
        }
        error_ = WriterError::wrong_state;
        return writerFail(WriterError::wrong_state);
    }

    // Convenience request + complete. Succeeds only when the
    // producer has already quiesced (producerStop(), stopDrain(),
    // or a refused tryEnqueue() under the request); otherwise the
    // request stays pending and the coordinator is untouched.
    // From failed it performs the same staging-only cleanup as
    // completeAbort() above.
    WriterResult abort(StagingAbortReason reason) {
        if (!requestAbort(reason)) return writerFail(WriterError::wrong_state);
        return completeAbort();
    }

private:
    bool fail(WriterError error) noexcept {
        error_ = error;
        return false;
    }

    // The bound ticket must still be the running coordinator's
    // current (issuer, generation, serial) ticket and the staging
    // must still be bound to that exact issuer, generation and
    // serial. Checked before every dequeue, mutation, finish and
    // overflow seal so a stale or foreign adapter cannot act on a
    // newer take or on another gate's staging.
    WriterError activeTicketError() const noexcept {
        // Non-allocating queries only: status() copies the armed
        // plan and the bound destination (std::string), so a
        // bad_alloc there would escape this noexcept function and
        // terminate the writer thread on a per-block check.
        if (coordinator_.phase() != CoordinatorPhase::running) return WriterError::wrong_state;
        if (coordinator_.currentTicket() != ticket_) return WriterError::stale_ticket;
        const std::optional<std::uint64_t> planGeneration = coordinator_.currentPlanGeneration();
        if (!planGeneration.has_value() || *planGeneration != ticket_.generation)
            return WriterError::stale_ticket;
        const auto stagingStatus = staging_.status();
        if (stagingStatus.generation != ticket_.generation ||
            stagingStatus.boundSerial != ticket_.serial ||
            stagingStatus.boundIssuer != ticket_.issuer)
            return WriterError::stale_ticket;
        return WriterError::none;
    }

    // A staging overflow cannot always wait for the request/ack close:
    // the producer may have called stopDrain() while the ring drained,
    // closing it before the writer sees the overflow. In that terminal
    // case seal the running coordinator exactly once so it cannot be
    // left running, then mark the adapter terminal.
    WriterResult handleOverflow() {
        if (staging_.requestAbort(ticket_, StagingAbortReason::overflow)) {
            // Record the terminal cause immediately. The adapter stays
            // bound only so requestAbort()/completeAbort() can finish the
            // staging quiesce handshake; pumpOnce()/drainAndFinish() keep
            // returning overflow and never treat it as a retry or finish.
            error_ = WriterError::overflow;
            return writerFail(WriterError::overflow);
        }
        const StagingPhase stagingPhase = staging_.status().phase;
        const auto coord = coordinator_.status();
        if ((stagingPhase == StagingPhase::closed || stagingPhase == StagingPhase::aborted) &&
            coord.phase == CoordinatorPhase::running && coord.ticket == ticket_) {
            (void)coordinator_.abort(ticket_, AbortReason::overflow);
            abortCompleted_ = true;
            const auto after = coordinator_.status();
            if (after.phase == CoordinatorPhase::failed &&
                after.error == multitrack_take::CoordinatorError::overflow) {
                error_ = WriterError::overflow;
                phase_ = WriterPhase::aborted;
            } else if (after.phase == CoordinatorPhase::failed) {
                error_ = WriterError::seal;
                phase_ = WriterPhase::failed;
            } else {
                error_ = WriterError::wrong_state;
                phase_ = WriterPhase::failed;
            }
            return writerFail(error_);
        }
        abortCompleted_ = true;
        error_ = WriterError::overflow;
        phase_ = WriterPhase::failed;
        return writerFail(WriterError::overflow);
    }

    // Validate the view against the bound geometry, apply the
    // frozen per-block mute snapshot, then push with the bound
    // ticket. Push failures leave the adapter failed: the core
    // has already sealed the common prefix, so finishing is
    // forbidden.
    WriterResult pushView(const StagedBlockView& view) {
        const WriterError active = activeTicketError();
        if (active != WriterError::none) return failResult(active, true);
        if (view.issuer != ticket_.issuer)
            return failResult(WriterError::stale_ticket, true);
        if (view.generation != ticket_.generation || view.trackCount != trackCount_ ||
            view.count == 0)
            return failResult(WriterError::frame_range, true);
        const std::size_t expected = static_cast<std::size_t>(view.count) * staging_.bytesPerFrame();
        for (std::size_t i = 0; i < trackCount_; ++i)
            if (view.tracks[i].size() != expected)
                return failResult(WriterError::frame_range, true);
        std::array<fw::MultiTrackFrame, kMaxMultiTracks> frames{};
        for (std::size_t i = 0; i < trackCount_; ++i) {
            frames[i] = fw::MultiTrackFrame{view.tracks[i]};
            const WriterError stillActive = activeTicketError();
            if (stillActive != WriterError::none) return failResult(stillActive, true);
            if (!coordinator_.setMuted(kinds_[i], view.muted[i]))
                return failResult(WriterError::wrong_state, true);
        }
        const TakeResult pushed = coordinator_.push(
            ticket_, std::span<const fw::MultiTrackFrame>(frames.data(), trackCount_),
            view.count, view.firstFrame);
        if (pushed.ok) return writerOk(true);
        WriterError error = WriterError::coordinator;
        if (pushed.error == TakeError::stale_ticket) error = WriterError::stale_ticket;
        else if (pushed.error == TakeError::bad_frame_count) error = WriterError::frame_range;
        else if (pushed.error == TakeError::wrong_state) error = WriterError::wrong_state;
        else if (pushed.error == TakeError::fault) error = WriterError::sink;
        return failResult(error, true);
    }

    WriterResult failResult(WriterError error, bool hadBlock) {
        error_ = error;
        phase_ = WriterPhase::failed;
        return writerFail(error, hadBlock);
    }

    MultiTrackStaging& staging_;
    MultiTrackTakeCoordinator& coordinator_;
    std::array<TrackKind, kMaxMultiTracks> kinds_{};
    std::size_t trackCount_ = 0;
    TakeTicket ticket_{};
    std::optional<StagingAbortReason> abortReason_;
    bool abortCompleted_ = false; // Staging handshake sealed; no second complete.
    WriterPhase phase_ = WriterPhase::idle;
    WriterError error_ = WriterError::none;
};

} // namespace fw::multitrack_writer
