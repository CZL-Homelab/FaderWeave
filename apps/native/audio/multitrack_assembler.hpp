// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Bounded, device-independent same-clock stem assembler: the
// producer-side half of the multitrack take that the per-output
// Feed::render() callbacks do not provide. Each device callback
// produces one output on its own clock; this header assembles
// those independent chunks only when they explicitly claim the
// same trusted clock domain, the same planned generation / real
// TakeTicket, and the same fixed frame interval.
//
// Header-only, device-free, R&D only. It opens no files, devices
// or threads, calls no sink, and is not wired into Feed, any
// backend or any host. It does NOT claim real asynchronous clock
// synchronisation: the caller asserts, per chunk, that the chunk
// belongs to the bound clock domain and interval. Two chunks
// from different clocks that happen to share a frame number are
// still rejected unless they carry the bound domain.
//
// Contract:
//   * Construction (control period) pre-allocates one fixed-size
//     buffer per track (framesPerBlock * bytesPerFrame). accept(),
//     stop() and abort() allocate nothing and do no I/O: they only
//     copy into the pre-allocated buffers and, once every planned
//     track has arrived for the pending interval, make exactly
//     one MultiTrackStaging::tryEnqueue() call.
//   * bind() (control period) freezes a 1..kMaxMultiTracks roster
//     of valid, reviewed, distinct TrackKinds in plan order, a
//     non-zero trusted clock domain, the plan generation and a
//     TakeTicket that MultiTrackStaging is already bound to with
//     staging.start(generation, ticket) and that the
//     MultiTrackTakeCoordinator is currently running with. The
//     roster is authorized only by an exact match against the
//     coordinator's current plan (generation and every kind /
//     reviewed flag in order): a caller-supplied roster that is
//     merely reviewed, distinct and the right size -- including
//     the same kinds in swapped order -- is not enough. bind()
//     also requires staging.nextFrame == 0, i.e. a fresh take
//     that has enqueued nothing. The assembler never issues a
//     ticket and never calls staging.start().
//   * A chunk is accepted only for the single expected interval
//     (expectedFirstFrame_, count == framesPerBlock, payload
//     length == count * bytesPerFrame), for a planned kind that
//     has not already arrived for that interval, under the bound
//     ticket and domain. Every rejection while staging remains open
//     is non-mutating: no bytes are copied, no present flag is set
//     and nothing is enqueued, so a bad chunk can neither submit
//     nor corrupt the other tracks of the pending interval. A
//     missing track is never zero-filled into a submission: the
//     block is enqueued only when all tracks are present, exactly
//     once. If staging is no longer open for the bound take
//     (draining, closed, aborting or aborted), accept() instead
//     fails closed: it drops any pending partial, marks the
//     assembler failed and, while the take is draining or aborting
//     on this exact ticket, records the producer quiesce. That
//     refusal is a producer promise to enqueue no more, so the
//     writer's drain/abort handshake can complete without waiting
//     for an acknowledgement that cannot arrive.
//   * Single producer thread: accept()/stop()/abort() are called
//     sequentially by the one producer that feeds staging. The
//     writer (consumer) thread is untouched here and dequeues
//     from staging as usual. No locks, no atomics.
//   * Generation guard: accept()/stop()/abort() re-verify that
//     staging is still bound to this assembler's exact
//     (issuer, generation, serial) before copying or calling any
//     producer quiesce. Staging may only be re-bound after a
//     quiescent close (single-producer / quiescent-start
//     contract); if it has been, a retained assembler from the
//     old take fails closed (stale_ticket) and never touches the
//     new take's ring -- this is not a claim of concurrent
//     cross-generation atomicity.
//   * stop() is a producer-side drain quiesce: it discards the
//     pending partial interval (never enqueued) -- so only
//     intervals already committed as whole blocks stay
//     deliverable -- and calls the producer-only
//     staging.stopDrain(). Committed blocks remain
//     deliverable; the writer still owns drain/finish. abort()
//     is a producer-side abort quiesce only: it discards the
//     pending partial, calls the producer-only
//     staging.producerStop(), and returns failure
//     (abort_pending) because the staging abort is NOT complete
//     -- the writer must still requestAbort() then, after the
//     producer quiesce ack, completeAbort(). Neither call fakes
//     a writer ack: beginDrain(), requestAbort() and
//     completeAbort() are consumer-side and are never called
//     from here.
//   * A staging rejection on a complete interval (full, or any
//     other error) drops the pending interval and fails the
//     assembler closed: no old payload is retried into a later
//     interval and no later accept() can submit it. If staging is
//     still bound to this assembler's exact ticket, it also records
//     the producer quiesce, since the failed assembler will never
//     enqueue again, so a writer's abort/overflow handshake can
//     complete without waiting forever for an acknowledgement.
//     That quiesce is an acknowledgement only: it does not request
//     an abort, touch another take's binding, or set/overwrite the
//     writer's first abort reason.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

#include "multitrack.hpp"
#include "multitrack_staging.hpp"
#include "multitrack_take.hpp"
#include "take_authorization.hpp"

namespace fw::multitrack_assembler {

using multitrack_staging::MultiTrackStaging;
using multitrack_staging::StagingError;
using multitrack_take::CoordinatorPhase;
using multitrack_take::MultiTrackTakeCoordinator;
using take_authorization::TakeTicket;
using take_authorization::TakeTrack;
using take_authorization::TrackKind;

enum class AssemblerPhase { idle, open, stopped, aborted, failed };

enum class AssemblerError {
    none,
    wrong_state,        // Not bound, or already stopped/aborted/failed.
    stale_ticket,       // Ticket is not the bound (issuer, generation, serial).
    unknown_kind,       // Kind is invalid or not in the bound roster.
    duplicate_track,    // Kind already arrived for the pending interval.
    wrong_clock_domain, // Domain id differs from the bound domain.
    untrusted_clock_domain, // Domain is not marked trusted.
    wrong_frame_range,  // firstFrame is not the expected one, or count != framesPerBlock.
    bad_length,         // Payload length is not count * bytesPerFrame.
    staging_full,       // Complete interval rejected by staging as full.
    staging_error,      // Complete interval rejected by staging otherwise.
    abort_pending,      // abort() quiesced the producer only; writer must finish the abort.
};

// A clock domain the caller explicitly trusts. id 0 or a domain
// not marked trusted is never accepted. The assembler compares
// the id and the trusted flag; it cannot verify that a device
// really runs on that clock.
struct ClockDomain {
    std::uint64_t id = 0;
    bool trusted = false;
    bool operator==(const ClockDomain&) const = default;
};

struct AssemblerResult {
    bool ok = false; // Chunk accepted (copied) or, for stop(), producer drain acked.
    AssemblerError error = AssemblerError::none;
    bool committed = false; // accept() only: the complete block was enqueued once.
};

inline AssemblerResult assemblerOk(bool committed = false) {
    return AssemblerResult{true, AssemblerError::none, committed};
}
inline AssemblerResult assemblerFail(AssemblerError error) {
    return AssemblerResult{false, error, false};
}

struct AssemblerStatus {
    AssemblerPhase phase = AssemblerPhase::idle;
    std::uint64_t generation = 0;
    std::uint64_t clockDomainId = 0;
    std::size_t trackCount = 0;
    std::uint32_t framesPerBlock = 0;
    std::uint32_t bytesPerFrame = 0;
    std::uint32_t expectedFirstFrame = 0; // Next interval to assemble; unchanged by rejections.
    std::size_t presentTracks = 0;        // Tracks copied for the pending interval.
    AssemblerError lastError = AssemblerError::none;
};

class SameClockStemAssembler {
public:
    // Control period only: allocates one buffer per planned track
    // slot (up to kMaxMultiTracks, before the roster is bound).
    // Validates bytesPerFrame (1..kMaxBytesPerFrame), the fixed
    // period length (1..kMaxBlockFrames, and no larger than the
    // staging block cap) and that the staging and coordinator
    // geometry matches. Throws std::invalid_argument on a bad
    // shape, like MultiTrackStaging. Both staging and coordinator
    // must outlive the assembler; bind() re-queries the
    // coordinator at control time and never holds a plan copy.
    SameClockStemAssembler(MultiTrackStaging& staging, MultiTrackTakeCoordinator& coordinator,
                           std::uint32_t bytesPerFrame, std::uint32_t framesPerBlock)
        : staging_(staging), coordinator_(coordinator), bytesPerFrame_(bytesPerFrame),
          framesPerBlock_(framesPerBlock) {
        if (bytesPerFrame == 0 || bytesPerFrame > kMaxBytesPerFrame || framesPerBlock == 0 ||
            framesPerBlock > multitrack_staging::kMaxBlockFrames ||
            staging.bytesPerFrame() != bytesPerFrame ||
            coordinator.bytesPerFrame() != bytesPerFrame ||
            staging.maxFramesPerBlock() < framesPerBlock)
            throw std::invalid_argument("multitrack assembler bounds");
        const std::size_t bytes =
            static_cast<std::size_t>(framesPerBlock) * bytesPerFrame;
        for (auto& buffer : buffers_) buffer.assign(bytes, 0);
    }
    SameClockStemAssembler(const SameClockStemAssembler&) = delete;
    SameClockStemAssembler& operator=(const SameClockStemAssembler&) = delete;
    SameClockStemAssembler(SameClockStemAssembler&&) = delete;
    SameClockStemAssembler& operator=(SameClockStemAssembler&&) = delete;

    std::uint32_t bytesPerFrame() const noexcept { return bytesPerFrame_; }
    std::uint32_t framesPerBlock() const noexcept { return framesPerBlock_; }
    // Frozen by bind(); empty while idle.
    std::span<const TrackKind> kinds() const noexcept {
        return std::span<const TrackKind>(kinds_.data(), trackCount_);
    }
    AssemblerStatus status() const noexcept {
        AssemblerStatus out;
        out.phase = phase_;
        out.generation = generation_;
        out.clockDomainId = clockDomain_.id;
        out.trackCount = trackCount_;
        out.framesPerBlock = framesPerBlock_;
        out.bytesPerFrame = bytesPerFrame_;
        out.expectedFirstFrame = expectedFirstFrame_;
        std::size_t present = 0;
        for (std::size_t i = 0; i < trackCount_; ++i)
            if (present_[i]) ++present;
        out.presentTracks = present;
        out.lastError = lastError_;
        return out;
    }

    // Control period only, idle -> open. Freezes the roster,
    // generation, ticket and clock domain. The caller must have
    // already bound staging with staging.start(generation, ticket)
    // for the same ticket and the coordinator must already be
    // running with that exact ticket; bind() verifies, in order:
    // the non-allocating coordinator phase / current ticket /
    // plan generation, the staging bound triple on an open,
    // unoverflowed, unquiesced ring whose nextFrame is still 0,
    // and -- via CoordinatorStatus, the only allocating query,
    // whose failure fails closed -- that the roster matches the
    // coordinator's current plan exactly, generation and every
    // kind / reviewed flag in plan order. Returns false with no
    // state change on any mismatch. Allocates nothing itself.
    bool bind(std::uint64_t generation, TakeTicket ticket, ClockDomain domain,
              std::span<const TakeTrack> roster) noexcept {
        if (phase_ != AssemblerPhase::idle || generation == 0 || !ticket.valid() ||
            ticket.generation != generation || domain.id == 0 || !domain.trusted ||
            roster.empty() || roster.size() > kMaxMultiTracks ||
            roster.size() != staging_.trackCount())
            return false;
        for (std::size_t i = 0; i < roster.size(); ++i) {
            if (!take_authorization::isValidTrackKind(roster[i].kind) || !roster[i].reviewed)
                return false;
            for (std::size_t j = 0; j < i; ++j)
                if (roster[j].kind == roster[i].kind) return false;
        }
        // Non-allocating coordinator gate first: a coordinator that
        // is not running this exact ticket cannot authorize a
        // roster, whatever the caller supplies.
        if (coordinator_.phase() != CoordinatorPhase::running ||
            coordinator_.currentTicket() != ticket ||
            !coordinator_.currentPlanGeneration().has_value() ||
            *coordinator_.currentPlanGeneration() != generation)
            return false;
        const auto stagingStatus = staging_.status();
        if (stagingStatus.phase != multitrack_staging::StagingPhase::open ||
            stagingStatus.overflowed || stagingStatus.abortRequested ||
            stagingStatus.producerQuiesced || stagingStatus.nextFrame != 0 ||
            stagingStatus.generation != generation ||
            stagingStatus.boundSerial != ticket.serial ||
            stagingStatus.boundIssuer != ticket.issuer)
            return false;
        // Roster authorization: only an exact match against the
        // coordinator's current plan counts. status() copies the
        // plan and bound destination, so an allocation failure
        // here fails closed instead of binding on a guess.
        multitrack_take::CoordinatorStatus coordStatus;
        try {
            coordStatus = coordinator_.status();
        } catch (...) {
            return false;
        }
        if (coordStatus.phase != CoordinatorPhase::running || coordStatus.ticket != ticket ||
            coordStatus.issuer != ticket.issuer || !coordStatus.plan.has_value() ||
            coordStatus.plan->generation != generation ||
            coordStatus.plan->trackCount != roster.size())
            return false;
        for (std::size_t i = 0; i < roster.size(); ++i) {
            if (coordStatus.plan->tracks[i].kind != roster[i].kind ||
                coordStatus.plan->tracks[i].reviewed != roster[i].reviewed)
                return false;
        }
        for (std::size_t i = 0; i < roster.size(); ++i) kinds_[i] = roster[i].kind;
        trackCount_ = roster.size();
        generation_ = generation;
        ticket_ = ticket;
        clockDomain_ = domain;
        expectedFirstFrame_ = 0;
        clearPending();
        lastError_ = AssemblerError::none;
        phase_ = AssemblerPhase::open;
        return true;
    }

    // Producer only, while open. Receives one chunk for one
    // planned kind. First re-verifies that staging is still bound
    // to the bound ticket and open, then validates ticket, clock
    // domain, kind, the expected interval and the fixed period
    // length, and that the
    // kind has not already arrived for this interval; every
    // rejection is non-mutating. On success the chunk is copied
    // into its pre-allocated buffer. When every planned track is
    // present for the interval, exactly one staging.tryEnqueue()
    // is made, in roster order, with the per-chunk mute snapshot.
    // If staging is no longer open for this bound take, the chunk
    // is refused and the assembler fails closed (drops the pending
    // partial); a draining/aborting staging on the same exact
    // ticket also gets the producer quiesce, since this refusal
    // means no further chunk will be submitted for the take.
    // ok=true with committed=false means "chunk stored, interval
    // still incomplete"; ok=false means the chunk was rejected
    // (or the complete interval was rejected by staging, which
    // also fails the assembler closed). Allocates nothing.
    AssemblerResult accept(TakeTicket ticket, ClockDomain domain, TrackKind kind,
                           std::span<const std::uint8_t> bytes, std::uint32_t firstFrame,
                           std::uint32_t count, bool muted = false) noexcept {
        if (phase_ != AssemblerPhase::open) return fail(AssemblerError::wrong_state);
        if (ticket != ticket_) return fail(AssemblerError::stale_ticket);
        // Generation guard before any copy: if staging has been
        // closed and re-bound to a newer take, this assembler's
        // pending partial belongs to a dead take and must neither
        // be copied nor committed into the new ring. Fail closed.
        const auto stagingStatus = staging_.status();
        if (stagingStatus.generation != ticket_.generation ||
            stagingStatus.boundSerial != ticket_.serial ||
            stagingStatus.boundIssuer != ticket_.issuer) {
            phase_ = AssemblerPhase::failed;
            return fail(AssemblerError::stale_ticket);
        }
        if (stagingStatus.phase != multitrack_staging::StagingPhase::open) {
            // Staging left open for this bound take (writer drain,
            // abort request, or a terminal close). This producer
            // refusal means no further chunk will be submitted, so
            // fail closed and acknowledge a pending drain/abort
            // instead of leaving the writer waiting for a quiesce
            // that can never arrive. No bytes are copied, and the
            // quiesce ack never touches another take or decides the
            // writer's first abort reason.
            const auto phase = stagingStatus.phase;
            clearPending();
            phase_ = AssemblerPhase::failed;
            if ((phase == multitrack_staging::StagingPhase::draining ||
                 phase == multitrack_staging::StagingPhase::aborting) &&
                stagingBoundToBoundTicket())
                staging_.producerStop();
            return fail(AssemblerError::wrong_state);
        }
        if (!domain.trusted) return fail(AssemblerError::untrusted_clock_domain);
        if (domain.id != clockDomain_.id) return fail(AssemblerError::wrong_clock_domain);
        std::size_t index = kMaxMultiTracks;
        if (take_authorization::isValidTrackKind(kind))
            for (std::size_t i = 0; i < trackCount_; ++i)
                if (kinds_[i] == kind) { index = i; break; }
        if (index == kMaxMultiTracks) return fail(AssemblerError::unknown_kind);
        if (firstFrame != expectedFirstFrame_ || count != framesPerBlock_)
            return fail(AssemblerError::wrong_frame_range);
        if (bytes.size() != static_cast<std::size_t>(count) * bytesPerFrame_)
            return fail(AssemblerError::bad_length);
        if (present_[index]) return fail(AssemblerError::duplicate_track);
        std::copy(bytes.begin(), bytes.end(), buffers_[index].begin());
        present_[index] = true;
        muted_[index] = muted;
        if (!allPresent()) return assemblerOk(false);
        return commit(firstFrame, count);
    }

    // Producer-side drain quiesce. Discards the pending partial
    // interval (it is never enqueued) and calls the producer-only
    // staging.stopDrain(): committed blocks stay deliverable and
    // the writer still owns drain/finish. ok reports staging's
    // result; the assembler is stopped either way once it was
    // open. Returns failure with no staging call when not open.
    // Allocates nothing.
    AssemblerResult stop() noexcept {
        if (phase_ != AssemblerPhase::open) return fail(AssemblerError::wrong_state);
        // Generation guard: never quiesce a staging that has been
        // re-bound to a newer take. This assembler is invalid, but
        // the new producer's ring must stay untouched.
        if (!stagingBoundToBoundTicket()) {
            phase_ = AssemblerPhase::failed;
            return fail(AssemblerError::stale_ticket);
        }
        clearPending();
        phase_ = AssemblerPhase::stopped;
        const bool acked = staging_.stopDrain();
        return acked ? assemblerOk() : fail(AssemblerError::wrong_state);
    }

    // Producer-side abort quiesce only. Discards the pending
    // partial interval and calls the producer-only
    // staging.producerStop(), so the writer's completeAbort() can
    // now proceed. Always returns failure (abort_pending) from an
    // open assembler: the staging abort is not complete -- the
    // writer must still requestAbort() then completeAbort() --
    // and no writer ack is faked here. Returns failure with no
    // staging call when not open. Allocates nothing.
    AssemblerResult abort() noexcept {
        if (phase_ != AssemblerPhase::open) return fail(AssemblerError::wrong_state);
        // Generation guard, as in stop(): producerStop() on a
        // re-bound staging would ack the new producer's quiesce.
        if (!stagingBoundToBoundTicket()) {
            phase_ = AssemblerPhase::failed;
            return fail(AssemblerError::stale_ticket);
        }
        clearPending();
        phase_ = AssemblerPhase::aborted;
        staging_.producerStop();
        return fail(AssemblerError::abort_pending);
    }

private:
    AssemblerResult fail(AssemblerError error) noexcept {
        lastError_ = error;
        return assemblerFail(error);
    }

    // Staging still bound to this assembler's exact ticket
    // triple (noexcept atomic snapshot, no allocation).
    bool stagingBoundToBoundTicket() const noexcept {
        const auto stagingStatus = staging_.status();
        return stagingStatus.generation == ticket_.generation &&
               stagingStatus.boundSerial == ticket_.serial &&
               stagingStatus.boundIssuer == ticket_.issuer;
    }

    bool allPresent() const noexcept {
        for (std::size_t i = 0; i < trackCount_; ++i)
            if (!present_[i]) return false;
        return true;
    }

    void clearPending() noexcept {
        present_.fill(false);
        muted_.fill(false);
    }

    // Exactly one tryEnqueue() for the now-complete interval, in
    // roster order. On any staging rejection the pending interval
    // is dropped and the assembler fails closed, so its payloads
    // can never be submitted later or into a different interval.
    AssemblerResult commit(std::uint32_t firstFrame, std::uint32_t count) noexcept {
        if (!stagingBoundToBoundTicket()) {
            clearPending();
            phase_ = AssemblerPhase::failed;
            return fail(AssemblerError::stale_ticket);
        }
        std::array<MultiTrackFrame, kMaxMultiTracks> frames{};
        for (std::size_t i = 0; i < trackCount_; ++i)
            frames[i].bytes = std::span<const std::uint8_t>(buffers_[i].data(),
                                                             static_cast<std::size_t>(count) * bytesPerFrame_);
        const StagingError error = staging_.tryEnqueue(
            ticket_, std::span<const MultiTrackFrame>(frames.data(), trackCount_), count,
            firstFrame, std::span<const bool>(muted_.data(), trackCount_));
        if (error != StagingError::none) {
            clearPending();
            phase_ = AssemblerPhase::failed;
            // The assembler is now closed and will never enqueue for
            // this take again. Record that quiesce on the same exact
            // binding so a writer abort/overflow handshake can complete
            // instead of waiting forever for a producer acknowledgement.
            // producerStop() is the ack only; the writer still owns the
            // abort request and its first reason.
            if (stagingBoundToBoundTicket()) staging_.producerStop();
            return fail(error == StagingError::full ? AssemblerError::staging_full
                                                    : AssemblerError::staging_error);
        }
        expectedFirstFrame_ = firstFrame + count;
        clearPending();
        return assemblerOk(true);
    }

    MultiTrackStaging& staging_;
    MultiTrackTakeCoordinator& coordinator_;
    std::uint32_t bytesPerFrame_ = 0;
    std::uint32_t framesPerBlock_ = 0;
    std::array<std::vector<std::uint8_t>, kMaxMultiTracks> buffers_{};
    std::array<TrackKind, kMaxMultiTracks> kinds_{};
    std::array<bool, kMaxMultiTracks> present_{};
    std::array<bool, kMaxMultiTracks> muted_{};
    std::size_t trackCount_ = 0;
    std::uint64_t generation_ = 0;
    TakeTicket ticket_{};
    ClockDomain clockDomain_{};
    std::uint32_t expectedFirstFrame_ = 0;
    AssemblerPhase phase_ = AssemblerPhase::idle;
    AssemblerError lastError_ = AssemblerError::none;
};

} // namespace fw::multitrack_assembler
