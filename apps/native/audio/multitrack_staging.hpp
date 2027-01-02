// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Bounded, pre-allocated producer -> writer staging for multi-track
// takes. Header-only, device-free, R&D only. It sits between the
// capture producer and the synchronous MultiTrackTakeCoordinator:
// the producer copies one whole block (one payload per track for
// one shared frame range) into a pre-allocated ring slot; the
// single writer consumer dequeues it and hands it to the
// coordinator, which alone touches sinks. This header opens no
// files, devices or threads and never calls a sink.
//
// SPSC ownership protocol (single producer, single consumer):
//   * head_ is written only by the producer, tail_ only by the
//     consumer. A slot is written by the producer only while
//     head - tail < capacity, and is handed back only after the
//     consumer has copied it out of the ring (see tryDequeue).
//     The monotonic uint32 cursors wrap at 2^32; pending is
//     computed by unsigned subtraction, which stays correct
//     across the wrap because pending is always < capacity.
//   * phase_, the bound (issuer, generation, serial) and every
//     counter are std::atomic; there is no lock and no allocation
//     after construction. The issuer is part of the binding: two
//     independent gates can both issue generation 1 / serial 1,
//     so a ticket is bound only when issuer, generation and
//     serial all match the ticket start() was given. This is NOT a
//     lock-free or hard-realtime guarantee (is_always_lock_free is
//     platform-dependent and
//     unclaimed here): enqueue is a bounded memcpy, but nothing
//     bounds scheduling latency.
//   * start() resets generation, ticket and cursors only from a
//     terminal phase with an empty ring -- the quiescent point
//     where neither side holds a slot or a pending request.
//   * Abort is a request/ack handshake, never a blind phase flip.
//     The consumer calls requestAbort(); the producer quiesces
//     (producerStop(), or its next tryEnqueue, which then
//     refuses without writing); only then may the consumer call
//     completeAbort() to discard the pending blocks. Until the
//     ack, tryDequeue delivers nothing further, so a block the
//     producer is still publishing can never be discarded out
//     from under it or delivered after the abort completes.
//     abort() is the convenience form: it succeeds only when
//     the producer has already quiesced.
//
// Full is explicit, never silent: a block that does not fit is
// rejected, the overflow counter and sticky overflowed flag are
// set, and no older block is overwritten or dropped. The owner
// must surface the overflow (typically by calling
// MultiTrackTakeCoordinator::abort with the current ticket);
// staging itself reports it, it does not decide the take's fate.
//
// Stop and abort are different outcomes. stopDrain() (producer-side
// quiesce ack) and beginDrain() (consumer-side, never an ack) keep
// every accepted block deliverable: the consumer may drain them
// before the producer stops, but closes only after both a genuine
// producer quiesce ack and an empty ring observed after that ack.
// An in-flight block may still publish after beginDrain(). A completed
// abort discards pending blocks and marks the take aborted; the
// coordinator must seal only what it already committed -- an
// aborted take is never complete. Mute is carried as a per-block
// snapshot; zero-filling muted tracks remains MultiTrack's job.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

#include "multitrack.hpp"
#include "take_authorization.hpp"

namespace fw::multitrack_staging {

using take_authorization::TakeTicket;

enum class StagingPhase { idle, open, draining, aborting, closed, aborted };
enum class StagingError { none, wrong_state, stale_ticket, bad_block, full };
enum class StagingAbortReason { overflow, interrupted };

inline constexpr std::size_t kMaxStagingBlocks = 256;
inline constexpr std::uint32_t kMaxBlockFrames = 4096;

struct StagedBlockView {
    std::uint64_t issuer = 0; // Issuer bound by start(); 0 = unissued.
    std::uint64_t generation = 0;
    std::uint32_t firstFrame = 0;
    std::uint32_t count = 0;
    std::size_t trackCount = 0;
    // Spans point into the consumer scratch slot, not the ring.
    // Stable until the next tryDequeue() or start(); abort() does
    // not touch the scratch, so a view survives an abort request.
    // The consumer must copy or hand the block to the coordinator
    // before dequeuing again.
    std::array<std::span<const std::uint8_t>, kMaxMultiTracks> tracks{};
    std::array<bool, kMaxMultiTracks> muted{};
};

struct StagingStatus {
    StagingPhase phase = StagingPhase::idle;
    std::uint64_t boundIssuer = 0; // Ticket issuer bound by start().
    std::uint64_t generation = 0;
    std::uint64_t boundSerial = 0; // Ticket serial bound by start().
    std::uint32_t nextFrame = 0; // Producer's expected next firstFrame.
    std::uint64_t enqueued = 0;
    std::uint64_t dequeued = 0;
    std::uint64_t dropped = 0; // Discarded by completeAbort(), never delivered.
    std::uint64_t overflowCount = 0;
    bool overflowed = false; // Sticky until the next start().
    // Sampled from two independent cursor loads: under
    // concurrency it may be stale, and is clamped to
    // [0, capacity] so a torn sample never reports a value
    // above the ring capacity. Exact only when quiescent.
    std::size_t pending = 0;
    bool abortRequested = false;
    bool producerQuiesced = false;
    // Non-empty only when an abort was requested for the current
    // take; empty means "no abort requested", never a stored
    // reason of none. Read from an atomic encoding, published
    // before abortRequested_ is released in requestAbort().
    std::optional<StagingAbortReason> abortReason;
};

class MultiTrackStaging {
public:
    // All storage (ring slots plus one consumer scratch slot) is
    // allocated here; tryEnqueue()/tryDequeue() allocate nothing.
    // Bounds: 1..kMaxStagingBlocks blocks, 1..kMaxMultiTracks
    // tracks, bytesPerFrame 1..kMaxBytesPerFrame, maxFramesPerBlock
    // 1..kMaxBlockFrames.
    MultiTrackStaging(std::size_t capacityBlocks, std::size_t trackCount,
                      std::uint32_t bytesPerFrame, std::uint32_t maxFramesPerBlock) {
        if (capacityBlocks == 0 || capacityBlocks > kMaxStagingBlocks ||
            trackCount == 0 || trackCount > kMaxMultiTracks || bytesPerFrame == 0 ||
            bytesPerFrame > kMaxBytesPerFrame || maxFramesPerBlock == 0 ||
            maxFramesPerBlock > kMaxBlockFrames)
            throw std::invalid_argument("multitrack staging bounds");
        capacity_ = capacityBlocks;
        trackCount_ = trackCount;
        bytesPerFrame_ = bytesPerFrame;
        maxFramesPerBlock_ = maxFramesPerBlock;
        const std::size_t maxBytes = static_cast<std::size_t>(maxFramesPerBlock) * bytesPerFrame;
        auto allocate = [&] {
            Slot slot;
            for (std::size_t t = 0; t < trackCount_; ++t) slot.storage[t].assign(maxBytes, 0);
            return slot;
        };
        slots_.reserve(capacity_);
        for (std::size_t i = 0; i < capacity_; ++i) slots_.push_back(allocate());
        scratch_ = allocate();
    }
    MultiTrackStaging(const MultiTrackStaging&) = delete;
    MultiTrackStaging& operator=(const MultiTrackStaging&) = delete;
    MultiTrackStaging(MultiTrackStaging&&) = delete;
    MultiTrackStaging& operator=(MultiTrackStaging&&) = delete;

    std::size_t capacityBlocks() const noexcept { return capacity_; }
    std::size_t trackCount() const noexcept { return trackCount_; }
    std::uint32_t bytesPerFrame() const noexcept { return bytesPerFrame_; }
    std::uint32_t maxFramesPerBlock() const noexcept { return maxFramesPerBlock_; }

    // Bind this staging to one take. Caller contract: ONLY the
    // coordinator owner may call this, and only after both the
    // producer and the consumer have fully stopped (no in-flight
    // tryEnqueue/tryDequeue, and any retained StagedBlockView
    // already copied or handed over). The terminal-phase and
    // empty-ring checks below are necessary sanity guards, not a
    // proof of quiescence: they cannot observe a thread that is
    // about to call in. Resets cursors, counters and the overflow
    // flag. Producer-side.
    bool start(std::uint64_t generation, TakeTicket ticket) {
        if ((phase_.load(std::memory_order_acquire) != StagingPhase::idle &&
             phase_.load(std::memory_order_acquire) != StagingPhase::closed &&
             phase_.load(std::memory_order_acquire) != StagingPhase::aborted) ||
            generation == 0 || generation <= lastGeneration_.load(std::memory_order_acquire) ||
            !ticket.valid() || ticket.generation != generation ||
            head_.load(std::memory_order_acquire) != tail_.load(std::memory_order_acquire))
            return false;
        lastGeneration_.store(generation, std::memory_order_relaxed);
        head_.store(0, std::memory_order_relaxed);
        tail_.store(0, std::memory_order_relaxed);
        boundGeneration_.store(generation, std::memory_order_relaxed);
        boundSerial_.store(ticket.serial, std::memory_order_relaxed);
        boundIssuer_.store(ticket.issuer, std::memory_order_relaxed);
        nextFrame_.store(0, std::memory_order_relaxed);
        enqueued_.store(0, std::memory_order_relaxed);
        dequeued_.store(0, std::memory_order_relaxed);
        dropped_.store(0, std::memory_order_relaxed);
        overflowCount_.store(0, std::memory_order_relaxed);
        overflowed_.store(false, std::memory_order_relaxed);
        abortRequested_.store(false, std::memory_order_relaxed);
        producerQuiesced_.store(false, std::memory_order_relaxed);
        abortReasonCode_.store(0, std::memory_order_relaxed);
        phase_.store(StagingPhase::open, std::memory_order_release);
        return true;
    }

    // Producer only, and only while open. Copies one whole block
    // into a pre-allocated slot: no sink I/O, no waiting on the
    // writer. The ticket must be the bound one and firstFrame must
    // be exactly the next expected frame (and within the shared
    // frame cap), so late or duplicated blocks are rejected.
    // Returns StagingError::full (and records the overflow)
    // instead of overwriting when the ring is full. If an abort
    // or drain was requested, a refusal by the bound producer
    // acknowledges quiescence. If the request races after the
    // final phase check, the accepted block may still publish;
    // the consumer must wait for the producer's later ack.
    StagingError tryEnqueue(TakeTicket ticket, std::span<const MultiTrackFrame> frames,
                            std::uint32_t count, std::uint32_t firstFrame,
                            std::span<const bool> muted) {
        const auto phase = phase_.load(std::memory_order_acquire);
        if (phase != StagingPhase::open) {
            // Only a refusal by the bound producer in a pending
            // drain or abort can acknowledge its quiescence.
            if ((phase == StagingPhase::draining || phase == StagingPhase::aborting) &&
                boundMatches(ticket))
                producerQuiesced_.store(true, std::memory_order_release);
            return StagingError::wrong_state;
        }
        // A producer acknowledgement permanently ends acceptance.
        if (producerQuiesced_.load(std::memory_order_acquire))
            return StagingError::wrong_state;
        if (!boundMatches(ticket)) return StagingError::stale_ticket;
        // Drain/abort may have raced the initial phase read. Now
        // that the ticket is known to be bound, acknowledge it
        // before validating/copying/recording overflow.
        const auto currentPhase = phase_.load(std::memory_order_acquire);
        if (currentPhase != StagingPhase::open) {
            if (currentPhase == StagingPhase::draining || currentPhase == StagingPhase::aborting)
                producerQuiesced_.store(true, std::memory_order_release);
            return StagingError::wrong_state;
        }
        const std::uint32_t next = nextFrame_.load(std::memory_order_acquire);
        if (frames.size() != trackCount_ || count == 0 || count > maxFramesPerBlock_ ||
            firstFrame != next || count > kMultiTrackCapacityFrames - next ||
            (muted.size() != 0 && muted.size() < trackCount_))
            return StagingError::bad_block;
        const std::size_t expected = static_cast<std::size_t>(count) * bytesPerFrame_;
        for (const MultiTrackFrame& frame : frames)
            if (frame.bytes.size() != expected) return StagingError::bad_block;
        const std::uint32_t head = head_.load(std::memory_order_acquire);
        const std::uint32_t tail = tail_.load(std::memory_order_acquire);
        if (head - tail >= capacity_) {
            overflowCount_.fetch_add(1, std::memory_order_relaxed);
            overflowed_.store(true, std::memory_order_relaxed);
            return StagingError::full;
        }
        Slot& slot = slots_[head % capacity_];
        for (std::size_t t = 0; t < trackCount_; ++t) {
            std::copy(frames[t].bytes.begin(), frames[t].bytes.end(), slot.storage[t].begin());
            slot.muted[t] = t < muted.size() ? muted[t] : false;
        }
        slot.firstFrame = firstFrame;
        slot.count = count;
        slot.trackCount = trackCount_;
        slot.generation = boundGeneration_.load(std::memory_order_acquire);
        slot.issuer = boundIssuer_.load(std::memory_order_acquire);
        // Re-check before publishing. If drain/abort arrived while
        // copying, refuse and acknowledge without publishing. If it
        // arrives after this last check, the consumer must wait for
        // a later genuine producer ack before terminal cleanup.
        if (phase_.load(std::memory_order_acquire) != StagingPhase::open) {
            producerQuiesced_.store(true, std::memory_order_release);
            return StagingError::wrong_state;
        }
        head_.store(head + 1, std::memory_order_release);
        nextFrame_.store(next + count, std::memory_order_relaxed);
        enqueued_.fetch_add(1, std::memory_order_relaxed);
        return StagingError::none;
    }

    // Consumer only. Copies the oldest block into the pre-allocated
    // consumer scratch slot and fills `out` from the scratch, and
    // only then releases tail_, handing the ring slot back to the
    // producer. The view is therefore stable until the next
    // tryDequeue() even when the producer immediately overwrites
    // the ring slot (capacity 1 included). Returns false when
    // empty, while an abort is requested, or after abort(); while
    // draining, an empty ring only closes after a producer ack.
    bool tryDequeue(StagedBlockView& out) {
        const auto phase = phase_.load(std::memory_order_acquire);
        if (phase == StagingPhase::aborting || phase == StagingPhase::aborted) return false;
        const std::uint32_t tail = tail_.load(std::memory_order_acquire);
        const std::uint32_t head = head_.load(std::memory_order_acquire);
        if (tail == head) {
            closeIfDrainedAndQuiescent();
            return false;
        }
        const Slot& slot = slots_[tail % capacity_];
        const std::size_t bytes = static_cast<std::size_t>(slot.count) * bytesPerFrame_;
        for (std::size_t t = 0; t < trackCount_; ++t)
            std::copy(slot.storage[t].begin(), slot.storage[t].begin() + static_cast<std::ptrdiff_t>(bytes),
                      scratch_.storage[t].begin());
        out.issuer = slot.issuer;
        out.generation = slot.generation;
        out.firstFrame = slot.firstFrame;
        out.count = slot.count;
        out.trackCount = slot.trackCount;
        out.muted = slot.muted;
        for (std::size_t t = 0; t < trackCount_; ++t)
            out.tracks[t] = std::span<const std::uint8_t>(scratch_.storage[t].data(), bytes);
        tail_.store(tail + 1, std::memory_order_release);
        dequeued_.fetch_add(1, std::memory_order_relaxed);
        closeIfDrainedAndQuiescent();
        return true;
    }

    // Consumer/writer-side drain request: Open -> draining, or true
    // if already draining/closed. Unlike stopDrain(), this is not a
    // producer quiesce ack: producerQuiesced_ is never set here, so a
    // consumer cannot release its own completeAbort() before the
    // producer actually stops. Refuses idle/aborting/aborted phases.
    bool beginDrain() {
        StagingPhase expected = phase_.load(std::memory_order_acquire);
        for (;;) {
            if (expected == StagingPhase::open) {
                if (phase_.compare_exchange_strong(expected, StagingPhase::draining,
                                                   std::memory_order_acq_rel,
                                                   std::memory_order_acquire))
                    return true;
                continue;
            }
            return expected == StagingPhase::draining || expected == StagingPhase::closed;
        }
    }

    // Producer-side. Open -> draining (or closed at once if the
    // ring is already empty). Queued blocks stay deliverable; the
    // ring closes automatically once the consumer has taken the
    // last one. Calling this is a quiesce ack: tryEnqueue refuses
    // afterwards. If an abort was requested -- including one
    // landing between the checks below -- this acks instead of
    // closing, so the consumer's completeAbort() is never
    // pre-empted by a closed phase. Idempotent while draining.
    bool stopDrain() {
        // Ack first: from here the producer promises no more
        // publishes, whatever the phase race below decides.
        producerQuiesced_.store(true, std::memory_order_release);
        StagingPhase expected = StagingPhase::open;
        if (!phase_.compare_exchange_strong(expected, StagingPhase::draining,
                                            std::memory_order_acq_rel,
                                            std::memory_order_acquire)) {
            // Lost the race: aborting/aborted/closed already own
            // the terminal decision; never overwrite them.
            if (expected == StagingPhase::draining) closeIfDrainedAndQuiescent();
            return expected == StagingPhase::draining || expected == StagingPhase::aborting;
        }
        closeIfDrainedAndQuiescent();
        return true;
    }

    // Producer-side explicit quiesce: the producer promises it
    // will not enqueue again for this take. This is the ack the
    // consumer's completeAbort() and terminal drain wait for;
    // stopDrain() and a bound producer's refused tryEnqueue()
    // under a pending drain/abort request also acknowledge it.
    void producerStop() noexcept {
        producerQuiesced_.store(true, std::memory_order_release);
    }

    // Consumer-side abort, phase 1: record the request and reason
    // (current ticket only). Delivers nothing further and discards
    // nothing yet. Returns false with no state change for a stale
    // ticket or a non-open/draining phase.
    //
    // The reason is frozen by the first successful phase CAS:
    // only the thread that wins open/draining -> aborting publishes
    // the code, and only then, before the abortRequested_ release
    // store. A repeat request that observes aborting, a request
    // that loses the CAS, and every failed request (stale ticket,
    // idle/closed/aborted) write nothing, so a later same-ticket
    // call can never rewrite a pending or sealed reason.
    bool requestAbort(TakeTicket ticket, StagingAbortReason reason) {
        if (!boundMatches(ticket)) return false;
        StagingPhase expected = phase_.load(std::memory_order_acquire);
        for (;;) {
            if (expected == StagingPhase::aborting)
                return true; // Idempotent repeat; the CAS winner owns the reason.
            if (expected != StagingPhase::open && expected != StagingPhase::draining)
                return false; // Terminal/idle: no state change.
            if (phase_.compare_exchange_strong(expected, StagingPhase::aborting,
                                               std::memory_order_acq_rel,
                                               std::memory_order_acquire)) {
                abortReasonCode_.store(static_cast<std::uint8_t>(reason) + 1,
                                       std::memory_order_release);
                abortRequested_.store(true, std::memory_order_release);
                return true;
            }
            // CAS failed: expected was refreshed. Loop and re-check
            // whether aborting (winner owns the reason) or a
            // terminal phase (no state change).
        }
    }

    // Consumer-side abort, phase 2: discard every pending block
    // (counted in dropped) and mark the take aborted. Only valid
    // once the producer has quiesced; until then it returns false
    // and the request stays pending, so a block still being
    // published is never discarded out from under the producer.
    bool completeAbort(TakeTicket ticket) {
        const auto phase = phase_.load(std::memory_order_acquire);
        if (phase != StagingPhase::aborting ||
            !producerQuiesced_.load(std::memory_order_acquire) || !boundMatches(ticket))
            return false;
        const std::uint32_t head = head_.load(std::memory_order_acquire);
        const std::uint32_t tail = tail_.load(std::memory_order_acquire);
        dropped_.fetch_add(head - tail, std::memory_order_relaxed);
        tail_.store(head, std::memory_order_release);
        phase_.store(StagingPhase::aborted, std::memory_order_release);
        return true;
    }

    // Convenience abort: request + complete. Succeeds only when
    // the producer has already quiesced (producerStop() first, or
    // a refused tryEnqueue under the request). Callers that race
    // a live producer should use requestAbort()/completeAbort()
    // explicitly instead of assuming this succeeds.
    bool abort(TakeTicket ticket, StagingAbortReason reason) {
        return requestAbort(ticket, reason) && completeAbort(ticket);
    }

    // Non-transactional snapshot: each field is read atomically,
    // but fields are independent loads and may describe slightly
    // different instants under concurrency. Callers that need a
    // consistent picture must observe both sides quiescent.
    StagingStatus status() const {
        StagingStatus out;
        out.phase = phase_.load(std::memory_order_acquire);
        out.boundIssuer = boundIssuer_.load(std::memory_order_acquire);
        out.generation = boundGeneration_.load(std::memory_order_acquire);
        out.boundSerial = boundSerial_.load(std::memory_order_acquire);
        out.nextFrame = nextFrame_.load(std::memory_order_acquire);
        out.enqueued = enqueued_.load(std::memory_order_acquire);
        out.dequeued = dequeued_.load(std::memory_order_acquire);
        out.dropped = dropped_.load(std::memory_order_acquire);
        out.overflowCount = overflowCount_.load(std::memory_order_acquire);
        out.overflowed = overflowed_.load(std::memory_order_acquire);
        out.abortRequested = abortRequested_.load(std::memory_order_acquire);
        out.producerQuiesced = producerQuiesced_.load(std::memory_order_acquire);
        // Report a reason only for a request this take actually
        // made; a stale code from a previous take reads as empty.
        const std::uint8_t code = abortReasonCode_.load(std::memory_order_acquire);
        if (out.abortRequested && code != 0)
            out.abortReason = static_cast<StagingAbortReason>(code - 1);
        const std::uint32_t head = head_.load(std::memory_order_acquire);
        const std::uint32_t tail = tail_.load(std::memory_order_acquire);
        // Unsigned difference: correct across the uint32 cursor
        // wrap because pending is always < capacity <= 256.
        const std::size_t diff = static_cast<std::size_t>(head - tail);
        out.pending = diff <= capacity_ ? diff : capacity_;
        return out;
    }

private:
    // Acquire the producer's release ack *before* reading the
    // cursors. A prior empty observation is not sufficient:
    // an enqueue that passed its final check may publish before
    // this ack. After it, no new head or overflow can be published.
    // A competing abort wins its phase CAS; never overwrite it.
    void closeIfDrainedAndQuiescent() noexcept {
        if (!producerQuiesced_.load(std::memory_order_acquire) ||
            phase_.load(std::memory_order_acquire) != StagingPhase::draining)
            return;
        if (head_.load(std::memory_order_acquire) != tail_.load(std::memory_order_acquire))
            return;
        StagingPhase expected = StagingPhase::draining;
        phase_.compare_exchange_strong(expected, StagingPhase::closed,
                                       std::memory_order_acq_rel,
                                       std::memory_order_acquire);
    }

    struct Slot {
        std::array<std::vector<std::uint8_t>, kMaxMultiTracks> storage{};
        std::array<bool, kMaxMultiTracks> muted{};
        std::uint64_t generation = 0;
        std::uint64_t issuer = 0;
        std::uint32_t firstFrame = 0;
        std::uint32_t count = 0;
        std::size_t trackCount = 0;
    };

    std::vector<Slot> slots_;
    Slot scratch_; // Consumer-owned copy buffer; one slot.
    std::size_t capacity_ = 0;
    std::size_t trackCount_ = 0;
    std::uint32_t bytesPerFrame_ = 0;
    std::uint32_t maxFramesPerBlock_ = 0;
    std::atomic<std::uint32_t> head_{0}; // Producer-owned write cursor.
    std::atomic<std::uint32_t> tail_{0}; // Consumer-owned read cursor.
    std::atomic<StagingPhase> phase_{StagingPhase::idle};
    std::atomic<std::uint64_t> boundGeneration_{0};
    std::atomic<std::uint64_t> lastGeneration_{0}; // Monotonic across start() calls.
    std::atomic<std::uint64_t> boundSerial_{0};
    std::atomic<std::uint64_t> boundIssuer_{0};

    // Full (issuer, generation, serial) match against the binding
    // set by start(). A foreign gate's ticket with the same
    // generation and serial does not match.
    bool boundMatches(TakeTicket ticket) const noexcept {
        return ticket.issuer == boundIssuer_.load(std::memory_order_acquire) &&
               ticket.generation == boundGeneration_.load(std::memory_order_acquire) &&
               ticket.serial == boundSerial_.load(std::memory_order_acquire);
    }
    std::atomic<std::uint32_t> nextFrame_{0};
    std::atomic<std::uint64_t> enqueued_{0};
    std::atomic<std::uint64_t> dequeued_{0};
    std::atomic<std::uint64_t> dropped_{0};
    std::atomic<std::uint64_t> overflowCount_{0};
    std::atomic<bool> overflowed_{false};
    std::atomic<bool> abortRequested_{false};
    std::atomic<bool> producerQuiesced_{false};
    // Atomic reason encoding: 0 = none, 1.. = StagingAbortReason + 1.
    // Written only by the requestAbort() caller that wins the
    // open/draining -> aborting CAS, before the abortRequested_
    // release store; repeats and failures never write it. Read
    // only by status(), gated on abortRequested_, so a torn
    // snapshot may omit the reason but never report a wrong one.
    std::atomic<std::uint8_t> abortReasonCode_{0};
};

} // namespace fw::multitrack_staging
