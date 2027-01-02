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
// SPSC contract, stated plainly: exactly one producer thread may
// call tryEnqueue()/stopDrain()/start(), exactly one consumer
// thread may call tryDequeue()/abort(). head_ is written only by
// the producer, tail_ only by the consumer, both atomics; there is
// no lock and no allocation after construction. That is lock-free
// in the atomic sense, NOT a hard-realtime guarantee: enqueue is
// a bounded memcpy, but nothing here bounds scheduling latency.
// Single-threaded use exercises the same code paths.
//
// Full is explicit, never silent: a block that does not fit is
// rejected, the overflow counter and sticky overflowed flag are
// set, and no older block is overwritten or dropped. The consumer
// or owner must surface the overflow (typically by calling
// MultiTrackTakeCoordinator::abort with the current ticket);
// staging itself reports it, it does not decide the take's fate.
//
// Stop and abort are different outcomes. stopDrain() keeps every
// queued block deliverable: the consumer drains them all, then
// the phase closes and the coordinator may finish(). abort()
// discards the pending blocks, marks the take aborted, and the
// coordinator must seal only what it already committed -- an
// aborted take is never complete. Mute is carried as a per-block
// snapshot; zero-filling muted tracks remains MultiTrack's job.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <span>
#include <vector>

#include "multitrack.hpp"
#include "take_authorization.hpp"

namespace fw::multitrack_staging {

using take_authorization::TakeTicket;

enum class StagingPhase { idle, open, draining, closed, aborted };
enum class StagingError { none, wrong_state, stale_ticket, bad_block, full };
enum class StagingAbortReason { overflow, interrupted };

inline constexpr std::size_t kMaxStagingBlocks = 256;
inline constexpr std::uint32_t kMaxBlockFrames = 4096;

struct StagedBlockView {
    std::uint64_t generation = 0;
    std::uint32_t firstFrame = 0;
    std::uint32_t count = 0;
    std::size_t trackCount = 0;
    // Spans point into the dequeued ring slot. Valid until the next
    // tryDequeue(), stopDrain() or abort() on this staging object:
    // the consumer must copy or hand the block to the coordinator
    // synchronously before dequeuing again.
    std::array<std::span<const std::uint8_t>, kMaxMultiTracks> tracks{};
    std::array<bool, kMaxMultiTracks> muted{};
};

struct StagingStatus {
    StagingPhase phase = StagingPhase::idle;
    std::uint64_t generation = 0;
    std::uint32_t nextFrame = 0; // Producer's expected next firstFrame.
    std::uint64_t enqueued = 0;
    std::uint64_t dequeued = 0;
    std::uint64_t dropped = 0; // Discarded by abort(), never delivered.
    std::uint64_t overflowCount = 0;
    bool overflowed = false; // Sticky until the next start().
    std::size_t pending = 0;
    std::optional<StagingAbortReason> abortReason;
};

class MultiTrackStaging {
public:
    // All storage is allocated here; tryEnqueue()/tryDequeue()
    // allocate nothing. Bounds: 1..kMaxStagingBlocks blocks,
    // 1..kMaxMultiTracks tracks, bytesPerFrame 1..kMaxBytesPerFrame,
    // maxFramesPerBlock 1..kMaxBlockFrames.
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
        slots_.reserve(capacity_);
        for (std::size_t i = 0; i < capacity_; ++i) {
            Slot slot;
            for (std::size_t t = 0; t < trackCount_; ++t) slot.storage[t].assign(maxBytes, 0);
            slots_.push_back(std::move(slot));
        }
    }
    MultiTrackStaging(const MultiTrackStaging&) = delete;
    MultiTrackStaging& operator=(const MultiTrackStaging&) = delete;
    MultiTrackStaging(MultiTrackStaging&&) = delete;
    MultiTrackStaging& operator=(MultiTrackStaging&&) = delete;

    std::size_t capacityBlocks() const noexcept { return capacity_; }
    std::size_t trackCount() const noexcept { return trackCount_; }
    std::uint32_t bytesPerFrame() const noexcept { return bytesPerFrame_; }
    std::uint32_t maxFramesPerBlock() const noexcept { return maxFramesPerBlock_; }

    // Bind this staging to one take: only from idle/closed/aborted,
    // generation non-zero, and the ticket must carry that same
    // generation. Resets indices, counters and the overflow flag.
    bool start(std::uint64_t generation, TakeTicket ticket) {
        if ((phase_ != StagingPhase::idle && phase_ != StagingPhase::closed &&
             phase_ != StagingPhase::aborted) || generation == 0 || !ticket.valid() ||
            ticket.generation != generation)
            return false;
        head_.store(0, std::memory_order_relaxed);
        tail_.store(0, std::memory_order_relaxed);
        generation_ = generation;
        ticket_ = ticket;
        nextFrame_ = 0;
        enqueued_ = dequeued_ = dropped_ = overflowCount_ = 0;
        overflowed_ = false;
        abortReason_.reset();
        phase_ = StagingPhase::open;
        return true;
    }

    // Producer only, and only while open. Copies one whole block
    // into a pre-allocated slot: no sink I/O, no waiting on the
    // writer. The ticket must be the bound one and firstFrame must
    // be exactly the next expected frame, so late or duplicated
    // blocks are rejected. Returns StagingError::full (and records
    // the overflow) instead of overwriting when the ring is full.
    StagingError tryEnqueue(TakeTicket ticket, std::span<const MultiTrackFrame> frames,
                            std::uint32_t count, std::uint32_t firstFrame,
                            std::span<const bool> muted) {
        if (phase_ != StagingPhase::open) return StagingError::wrong_state;
        if (ticket != ticket_) return StagingError::stale_ticket;
        if (frames.size() != trackCount_ || count == 0 || count > maxFramesPerBlock_ ||
            firstFrame != nextFrame_ ||
            (muted.size() != 0 && muted.size() < trackCount_))
            return StagingError::bad_block;
        const std::size_t expected = static_cast<std::size_t>(count) * bytesPerFrame_;
        for (const MultiTrackFrame& frame : frames)
            if (frame.bytes.size() != expected) return StagingError::bad_block;
        const std::uint32_t head = head_.load(std::memory_order_acquire);
        const std::uint32_t tail = tail_.load(std::memory_order_acquire);
        if (head - tail >= capacity_) {
            ++overflowCount_;
            overflowed_ = true;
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
        slot.generation = generation_;
        head_.store(head + 1, std::memory_order_release);
        nextFrame_ += count;
        ++enqueued_;
        return StagingError::none;
    }

    // Consumer only. Fills `out` with the oldest block's metadata
    // and spans into its ring slot (see StagedBlockView). Returns
    // false when empty; while draining, an empty ring closes the
    // phase. After abort() or before start() it returns false.
    bool tryDequeue(StagedBlockView& out) {
        const std::uint32_t tail = tail_.load(std::memory_order_acquire);
        const std::uint32_t head = head_.load(std::memory_order_acquire);
        if (tail == head) {
            if (phase_ == StagingPhase::draining) phase_ = StagingPhase::closed;
            return false;
        }
        const Slot& slot = slots_[tail % capacity_];
        out.generation = slot.generation;
        out.firstFrame = slot.firstFrame;
        out.count = slot.count;
        out.trackCount = slot.trackCount;
        out.muted = slot.muted;
        const std::size_t bytes = static_cast<std::size_t>(slot.count) * bytesPerFrame_;
        for (std::size_t t = 0; t < trackCount_; ++t)
            out.tracks[t] = std::span<const std::uint8_t>(slot.storage[t].data(), bytes);
        tail_.store(tail + 1, std::memory_order_release);
        ++dequeued_;
        if (phase_ == StagingPhase::draining && tail_.load(std::memory_order_acquire) ==
                                                    head_.load(std::memory_order_acquire))
            phase_ = StagingPhase::closed;
        return true;
    }

    // Open -> draining (or closed at once if already empty).
    // Queued blocks stay deliverable; the ring closes
    // automatically once the consumer has taken the last one.
    // Idempotent while draining.
    bool stopDrain() {
        if (phase_ == StagingPhase::open) {
            phase_ = head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire)
                         ? StagingPhase::closed
                         : StagingPhase::draining;
            return true;
        }
        return phase_ == StagingPhase::draining;
    }

    // Open/draining -> aborted, current ticket only. Pending
    // blocks are discarded (counted in dropped) and never delivered;
    // the coordinator must seal only what it already committed.
    // A stale ticket changes nothing. The sticky overflow flag,
    // if set, is retained for reporting.
    bool abort(TakeTicket ticket, StagingAbortReason reason) {
        if ((phase_ != StagingPhase::open && phase_ != StagingPhase::draining) ||
            ticket != ticket_)
            return false;
        const std::uint32_t head = head_.load(std::memory_order_acquire);
        const std::uint32_t tail = tail_.load(std::memory_order_acquire);
        dropped_ += head - tail;
        tail_.store(head, std::memory_order_release);
        abortReason_ = reason;
        phase_ = StagingPhase::aborted;
        return true;
    }

    StagingStatus status() const {
        StagingStatus out;
        out.phase = phase_;
        out.generation = generation_;
        out.nextFrame = nextFrame_;
        out.enqueued = enqueued_;
        out.dequeued = dequeued_;
        out.dropped = dropped_;
        out.overflowCount = overflowCount_;
        out.overflowed = overflowed_;
        out.abortReason = abortReason_;
        const std::uint32_t head = head_.load(std::memory_order_acquire);
        const std::uint32_t tail = tail_.load(std::memory_order_acquire);
        out.pending = head >= tail ? head - tail : 0;
        return out;
    }

private:
    struct Slot {
        std::array<std::vector<std::uint8_t>, kMaxMultiTracks> storage{};
        std::array<bool, kMaxMultiTracks> muted{};
        std::uint64_t generation = 0;
        std::uint32_t firstFrame = 0;
        std::uint32_t count = 0;
        std::size_t trackCount = 0;
    };

    std::vector<Slot> slots_;
    std::size_t capacity_ = 0;
    std::size_t trackCount_ = 0;
    std::uint32_t bytesPerFrame_ = 0;
    std::uint32_t maxFramesPerBlock_ = 0;
    std::atomic<std::uint32_t> head_{0}; // Producer-owned write cursor.
    std::atomic<std::uint32_t> tail_{0}; // Consumer-owned read cursor.
    StagingPhase phase_ = StagingPhase::idle;
    std::uint64_t generation_ = 0;
    TakeTicket ticket_{};
    std::uint32_t nextFrame_ = 0;
    std::uint64_t enqueued_ = 0;
    std::uint64_t dequeued_ = 0;
    std::uint64_t dropped_ = 0;
    std::uint64_t overflowCount_ = 0;
    bool overflowed_ = false;
    std::optional<StagingAbortReason> abortReason_;
};

} // namespace fw::multitrack_staging
