// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// R&D-only, device-free "one callback = one complete coherent block"
// owner facade over fw::multitrack_assembler::SameClockStemAssembler.
//
// This header is not production wiring: it opens no devices, files,
// threads or network, is linked into no host and changes no existing
// production interface (Mixer, Feed, Recorder, staging, writer and
// assembler are untouched). It is the small owner boundary for a
// callback that has already rendered every planned output for one
// block: the callback submits the ordered output views once, and the
// owner admits either all of them for that exact interval or none.
//
// Clock domain, generation and order are caller assertions, not proof
// of a hardware clock or real device synchronisation:
//   * bind() delegates all authorization to SameClockStemAssembler: the
//     coordinator must be running with this exact TakeTicket and plan,
//     staging must be fresh and bound to the same issuer/generation/
//     serial, and the roster must match the reviewed plan in order. A
//     caller-declared trusted clock domain id is frozen for the take.
//   * submit() is the single callback boundary. Every output must carry
//     a planned TrackKind exactly once, in plan order, under the bound
//     trusted clock domain and ticket, with the fixed block count and
//     frame interval. Different trusted clock domains are refused as
//     mixed_clock_domain; chunks from different clocks are never
//     stitched into one block. The check is a metadata comparison only
//     and claims no real clock synchronisation.
//   * Admission is whole-block: all views are validated before the
//     assembler is touched, duplicate/overlapping output views are
//     refused, and equal content in genuinely distinct spans (for
//     example independent legal silence) is still accepted. This
//     one-source-view-per-track alias rule is an intentionally strict
//     R&D model contract, not a production requirement or claim: a
//     production mixer may legally route the same tap/buffer to several
//     tracks and would need its own ownership/copy rule. A rejected
//     submission copies no bytes and advances no interval; only a
//     complete valid block is passed to the assembler, which makes the
//     one staging enqueue.
//   * Order is exact and contiguous: a block earlier than the expected
//     interval is refused as late_block, a later one as frame_gap.
//     Neither fills, fabricates nor repeats frames. A staging fault or
//     a closed/aborted take fails the owner closed; no old payload is
//     retried into a later interval or take. Once the owner reaches a
//     terminal phase, lastError freezes at the transition cause: later
//     refused submit()/stop()/abort() calls return wrong_state without
//     rewriting it.
//   * stop() forwards the producer drain quiesce; abort() forwards the
//     producer abort quiesce only and returns abort_pending because the
//     writer still owns requestAbort()/completeAbort(). Neither fakes a
//     writer ack or a completed seal.
//
// Construction takes a reference to an existing assembler; the
// assembler, staging and coordinator must outlive the owner. The owner
// allocates nothing, takes no locks and does no I/O. Single producer
// thread: submit()/stop()/abort() are sequential, as in the assembler.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <stdexcept>
#include <vector>

#include "multitrack_assembler.hpp"
#include "multitrack.hpp"
#include "take_authorization.hpp"

namespace fw::block_owner {

using multitrack_assembler::AssemblerError;
using multitrack_assembler::AssemblerPhase;
using multitrack_assembler::AssemblerResult;
using multitrack_assembler::ClockDomain;
using multitrack_assembler::SameClockStemAssembler;
using take_authorization::TakeTicket;
using take_authorization::TakeTrack;
using take_authorization::TrackKind;

enum class OwnerPhase { idle, open, stopped, aborted, failed };

enum class OwnerError {
    none,
    wrong_state,
    stale_ticket,
    untrusted_clock_domain,
    mixed_clock_domain, // Trusted domain id differs from the bound one.
    missing_track,      // Fewer output views than planned tracks.
    extra_track,        // More output views than planned tracks.
    unknown_kind,
    duplicate_track,
    order_mismatch,
    duplicate_view, // Two output spans overlap/alias the same bytes.
    bad_shape,      // Count, frame length or mute span shape mismatch.
    late_block,     // firstFrame < expected next interval.
    frame_gap,      // firstFrame > expected next interval (a gap).
    frame_range,    // Interval would exceed the shared frame capacity.
    staging_full,
    staging_error,
    assembler_rejected,
    abort_pending, // Producer abort quiesce only; writer must finish.
};

inline const char* ownerErrorName(OwnerError error) noexcept {
    switch (error) {
        case OwnerError::none: return "none";
        case OwnerError::wrong_state: return "wrong_state";
        case OwnerError::stale_ticket: return "stale_ticket";
        case OwnerError::untrusted_clock_domain: return "untrusted_clock_domain";
        case OwnerError::mixed_clock_domain: return "mixed_clock_domain";
        case OwnerError::missing_track: return "missing_track";
        case OwnerError::extra_track: return "extra_track";
        case OwnerError::unknown_kind: return "unknown_kind";
        case OwnerError::duplicate_track: return "duplicate_track";
        case OwnerError::order_mismatch: return "order_mismatch";
        case OwnerError::duplicate_view: return "duplicate_view";
        case OwnerError::bad_shape: return "bad_shape";
        case OwnerError::late_block: return "late_block";
        case OwnerError::frame_gap: return "frame_gap";
        case OwnerError::frame_range: return "frame_range";
        case OwnerError::staging_full: return "staging_full";
        case OwnerError::staging_error: return "staging_error";
        case OwnerError::assembler_rejected: return "assembler_rejected";
        case OwnerError::abort_pending: return "abort_pending";
    }
    return "unknown";
}

struct OutputBlock {
    TrackKind kind = TrackKind::Programme;
    std::span<const std::uint8_t> bytes{};
};

struct OwnerResult {
    bool ok = false;
    OwnerError error = OwnerError::none;
    bool committed = false; // Whole block enqueued exactly once.
    std::size_t trackIndex = 0;
};

struct OwnerStatus {
    OwnerPhase phase = OwnerPhase::idle;
    std::uint64_t generation = 0;
    std::uint64_t clockDomainId = 0;
    std::size_t trackCount = 0;
    std::uint32_t framesPerBlock = 0;
    std::uint32_t bytesPerFrame = 0;
    std::uint32_t expectedFirstFrame = 0;
    OwnerError lastError = OwnerError::none;
};

inline OwnerResult ownerOk(bool committed) {
    return OwnerResult{true, OwnerError::none, committed, 0};
}

inline OwnerResult ownerFail(OwnerError error, std::size_t trackIndex = 0) {
    return OwnerResult{false, error, false, trackIndex};
}

namespace owner_detail {

// Half-open overlap on valid byte spans, compared with std::less's
// strict total order (no integer address addition that could wrap).
inline bool spansOverlap(std::span<const std::uint8_t> left,
                         std::span<const std::uint8_t> right) noexcept {
    if (left.empty() || right.empty()) return false;
    const std::less<const std::uint8_t*> less;
    return less(left.data(), right.data() + right.size()) &&
           less(right.data(), left.data() + left.size());
}

} // namespace owner_detail

// Optional control-period preparation for a legitimate one-source,
// multi-tap callback. The owner refuses overlapping output spans because
// two aliases cannot by themselves prove they represent independent stem
// data. A caller that really does fan one rendered source to several
// planned tracks can explicitly copy it into distinct pre-allocated
// views with this helper before submit().
//
// Construction allocates one bounded block buffer per slot. prepare()
// validates the whole shape first, copies each input into its own slot
// with std::copy, and allocates nothing, takes no locks and does no I/O.
// Inputs must be caller-owned source spans that do not overlap this
// helper's internal storage; the returned prepared views stay valid
// until the next prepare() or destruction and must be handed to the
// owner synchronously before then. This only materialises distinct byte
// ranges: it proves no hardware clock, device callback or provenance.
class CanonicalBlockCopies {
public:
    CanonicalBlockCopies(std::uint32_t framesPerBlock, std::uint32_t bytesPerFrame,
                         std::size_t maxTracks)
        : framesPerBlock_(framesPerBlock), bytesPerFrame_(bytesPerFrame),
          maxTracks_(maxTracks) {
        if (framesPerBlock == 0 ||
            framesPerBlock > multitrack_staging::kMaxBlockFrames ||
            bytesPerFrame == 0 || bytesPerFrame > kMaxBytesPerFrame ||
            maxTracks == 0 || maxTracks > kMaxMultiTracks)
            throw std::invalid_argument("canonical block copy bounds");
        blockBytes_ = static_cast<std::size_t>(framesPerBlock) * bytesPerFrame;
        for (std::size_t i = 0; i < maxTracks_; ++i) storage_[i].assign(blockBytes_, 0);
    }
    CanonicalBlockCopies(const CanonicalBlockCopies&) = delete;
    CanonicalBlockCopies& operator=(const CanonicalBlockCopies&) = delete;
    CanonicalBlockCopies(CanonicalBlockCopies&&) = delete;
    CanonicalBlockCopies& operator=(CanonicalBlockCopies&&) = delete;

    std::uint32_t framesPerBlock() const noexcept { return framesPerBlock_; }
    std::uint32_t bytesPerFrame() const noexcept { return bytesPerFrame_; }
    std::size_t maxTracks() const noexcept { return maxTracks_; }
    std::size_t blockBytes() const noexcept { return blockBytes_; }

    // Copies inputs[i] into slot i and writes a distinct OutputBlock
    // span for each into prepared[i]. The same source span may appear in
    // several inputs (one-source multi-tap); the resulting prepared spans
    // never overlap. Any shape mismatch or input aliasing internal storage
    // returns false before any destination byte or prepared entry changes.
    bool prepare(std::span<const OutputBlock> inputs, std::uint32_t count,
                 std::span<OutputBlock> prepared) noexcept {
        if (inputs.empty() || inputs.size() > maxTracks_ || prepared.size() != inputs.size() ||
            count != framesPerBlock_)
            return false;
        const std::size_t bytes = static_cast<std::size_t>(count) * bytesPerFrame_;
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            if (inputs[i].bytes.size() != bytes) return false;
            for (std::size_t s = 0; s < maxTracks_; ++s) {
                const std::span<const std::uint8_t> slot(
                    storage_[s].data(), storage_[s].size());
                if (owner_detail::spansOverlap(inputs[i].bytes, slot)) return false;
            }
        }
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            std::copy(inputs[i].bytes.begin(), inputs[i].bytes.end(), storage_[i].begin());
            prepared[i].kind = inputs[i].kind;
            prepared[i].bytes =
                std::span<const std::uint8_t>(storage_[i].data(), bytes);
        }
        return true;
    }

private:
    std::uint32_t framesPerBlock_ = 0;
    std::uint32_t bytesPerFrame_ = 0;
    std::size_t maxTracks_ = 0;
    std::size_t blockBytes_ = 0;
    std::array<std::vector<std::uint8_t>, kMaxMultiTracks> storage_{};
};

class SameClockBlockOwner {
public:
    explicit SameClockBlockOwner(SameClockStemAssembler& assembler) noexcept
        : assembler_(assembler), bytesPerFrame_(assembler.bytesPerFrame()),
          framesPerBlock_(assembler.framesPerBlock()) {}
    SameClockBlockOwner(const SameClockBlockOwner&) = delete;
    SameClockBlockOwner& operator=(const SameClockBlockOwner&) = delete;
    SameClockBlockOwner(SameClockBlockOwner&&) = delete;
    SameClockBlockOwner& operator=(SameClockBlockOwner&&) = delete;

    std::uint32_t framesPerBlock() const noexcept { return framesPerBlock_; }
    std::uint32_t bytesPerFrame() const noexcept { return bytesPerFrame_; }
    std::uint32_t expectedFirstFrame() const noexcept { return expectedFirstFrame_; }

    OwnerStatus status() const noexcept {
        OwnerStatus out;
        out.phase = phase_;
        out.generation = generation_;
        out.clockDomainId = domain_.id;
        out.trackCount = trackCount_;
        out.framesPerBlock = framesPerBlock_;
        out.bytesPerFrame = bytesPerFrame_;
        out.expectedFirstFrame = expectedFirstFrame_;
        out.lastError = lastError_;
        return out;
    }

    // Control period only, idle -> open. Authorization is entirely the
    // existing assembler's bind(): exact running coordinator ticket and
    // plan roster, fresh staging and caller-declared trusted domain.
    // Any failure changes no owner state.
    bool bind(std::uint64_t generation, TakeTicket ticket, ClockDomain domain,
              std::span<const TakeTrack> roster) noexcept {
        if (phase_ != OwnerPhase::idle) return false;
        if (!assembler_.bind(generation, ticket, domain, roster)) return false;
        trackCount_ = roster.size();
        for (std::size_t i = 0; i < trackCount_; ++i) kinds_[i] = roster[i].kind;
        generation_ = generation;
        ticket_ = ticket;
        domain_ = domain;
        expectedFirstFrame_ = 0;
        lastError_ = OwnerError::none;
        phase_ = OwnerPhase::open;
        return true;
    }

    // One callback = one complete coherent block. `outputs` must contain
    // every planned TrackKind once in plan order; `count` must equal the
    // fixed block period and each view must be count * bytesPerFrame
    // bytes. All structural checks run before any assembler call, so a
    // rejection copies no bytes and changes neither the pending partial
    // nor the expected interval. Only a fully valid block is passed to
    // the assembler in roster order and committed once.
    OwnerResult submit(TakeTicket ticket, ClockDomain domain,
                       std::span<const OutputBlock> outputs, std::uint32_t firstFrame,
                       std::uint32_t count, std::span<const bool> muted = {}) noexcept {
        if (phase_ != OwnerPhase::open)
            return ownerFail(OwnerError::wrong_state);
        if (ticket != ticket_)
            return fail(OwnerError::stale_ticket);
        if (!domain.trusted)
            return fail(OwnerError::untrusted_clock_domain);
        if (domain.id != domain_.id)
            return fail(OwnerError::mixed_clock_domain);
        if (outputs.size() < trackCount_)
            return fail(OwnerError::missing_track, outputs.size());
        if (outputs.size() > trackCount_)
            return fail(OwnerError::extra_track, trackCount_);
        if (!muted.empty() && muted.size() != trackCount_)
            return fail(OwnerError::bad_shape);
        for (std::size_t i = 0; i < trackCount_; ++i) {
            const TrackKind kind = outputs[i].kind;
            if (!take_authorization::isValidTrackKind(kind))
                return fail(OwnerError::unknown_kind, i);
            for (std::size_t j = 0; j < i; ++j)
                if (outputs[j].kind == kind)
                    return fail(OwnerError::duplicate_track, i);
            if (kind != kinds_[i])
                return fail(OwnerError::order_mismatch, i);
        }
        if (count == 0 || count != framesPerBlock_)
            return fail(OwnerError::bad_shape);
        const std::size_t expectedBytes = static_cast<std::size_t>(count) * bytesPerFrame_;
        for (std::size_t i = 0; i < trackCount_; ++i) {
            if (outputs[i].bytes.size() != expectedBytes)
                return fail(OwnerError::bad_shape, i);
            for (std::size_t j = 0; j < i; ++j)
                if (owner_detail::spansOverlap(outputs[i].bytes, outputs[j].bytes))
                    return fail(OwnerError::duplicate_view, i);
        }
        if (firstFrame < expectedFirstFrame_)
            return fail(OwnerError::late_block);
        if (firstFrame > expectedFirstFrame_)
            return fail(OwnerError::frame_gap);
        if (firstFrame > kMultiTrackCapacityFrames - count)
            return fail(OwnerError::frame_range);

        AssemblerResult last{};
        for (std::size_t i = 0; i < trackCount_; ++i) {
            const auto accepted = assembler_.accept(
                ticket_, domain_, outputs[i].kind, outputs[i].bytes, firstFrame, count,
                muted.empty() ? false : muted[i]);
            if (!accepted.ok) {
                phase_ = OwnerPhase::failed;
                return fail(mapAssemblerError(accepted.error), i);
            }
            if (i + 1 < trackCount_ && accepted.committed) {
                phase_ = OwnerPhase::failed;
                return fail(OwnerError::assembler_rejected, i);
            }
            last = accepted;
        }
        if (!last.ok || !last.committed) {
            phase_ = OwnerPhase::failed;
            return fail(OwnerError::assembler_rejected, trackCount_);
        }
        expectedFirstFrame_ = firstFrame + count;
        return ownerOk(true);
    }

    // Producer drain quiesce only: discards the pending partial (there is
    // none from an accepted whole block) and forwards the real ack.
    AssemblerResult stop() noexcept {
        if (phase_ != OwnerPhase::open)
            return multitrack_assembler::assemblerFail(AssemblerError::wrong_state);
        const AssemblerResult result = assembler_.stop();
        if (result.ok) {
            phase_ = OwnerPhase::stopped;
        } else {
            phase_ = OwnerPhase::failed;
            lastError_ = mapAssemblerError(result.error);
        }
        return result;
    }

    // Producer abort quiesce only: returns failure with abort_pending
    // because the writer still must requestAbort()/completeAbort().
    AssemblerResult abort() noexcept {
        if (phase_ != OwnerPhase::open)
            return multitrack_assembler::assemblerFail(AssemblerError::wrong_state);
        const AssemblerResult result = assembler_.abort();
        if (result.error == AssemblerError::abort_pending)
            phase_ = OwnerPhase::aborted;
        else
            phase_ = OwnerPhase::failed;
        lastError_ = mapAssemblerError(result.error);
        return result;
    }

private:
    OwnerResult fail(OwnerError error, std::size_t trackIndex = 0) noexcept {
        lastError_ = error;
        return ownerFail(error, trackIndex);
    }

    static OwnerError mapAssemblerError(AssemblerError error) noexcept {
        switch (error) {
            case AssemblerError::none: return OwnerError::none;
            case AssemblerError::wrong_state: return OwnerError::wrong_state;
            case AssemblerError::stale_ticket: return OwnerError::stale_ticket;
            case AssemblerError::unknown_kind: return OwnerError::unknown_kind;
            case AssemblerError::duplicate_track: return OwnerError::duplicate_track;
            case AssemblerError::wrong_clock_domain: return OwnerError::mixed_clock_domain;
            case AssemblerError::untrusted_clock_domain: return OwnerError::untrusted_clock_domain;
            case AssemblerError::wrong_frame_range: return OwnerError::frame_gap;
            case AssemblerError::bad_length: return OwnerError::bad_shape;
            case AssemblerError::staging_full: return OwnerError::staging_full;
            case AssemblerError::staging_error: return OwnerError::staging_error;
            case AssemblerError::abort_pending: return OwnerError::abort_pending;
        }
        return OwnerError::assembler_rejected;
    }

    SameClockStemAssembler& assembler_;
    std::uint32_t bytesPerFrame_ = 0;
    std::uint32_t framesPerBlock_ = 0;
    std::array<TrackKind, kMaxMultiTracks> kinds_{};
    std::size_t trackCount_ = 0;
    std::uint64_t generation_ = 0;
    TakeTicket ticket_{};
    ClockDomain domain_{};
    std::uint32_t expectedFirstFrame_ = 0;
    OwnerPhase phase_ = OwnerPhase::idle;
    OwnerError lastError_ = OwnerError::none;
};

} // namespace fw::block_owner
