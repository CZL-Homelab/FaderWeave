// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Test-only, device-free capture seam for the multitrack R&D path.
// It converts already-rendered post-limiter fw::Frame blocks into the
// exact stereo float32 little-endian byte layout expected by
// MultiTrackStaging/DisposableWavSink, and (below, in later work) feeds
// complete same-clock synthetic blocks to SameClockStemAssembler.
//
// This header opens no files, devices or threads and is never part of
// the production mixer, Recorder or any host. It does not claim real
// device clock synchronisation: any shared domain/ticket/roster is
// caller-asserted metadata, not a clock or authorization proof.
//
// Serialization contract:
//   * Caller supplies both the input fw::Frame span and a pre-allocated
//     output byte span. The packer allocates nothing and does no I/O.
//   * The output span must be exactly frames.size() * 8 bytes: two
//     interleaved float32 samples (left then right) per frame, each
//     encoded least-significant byte first from the IEEE-754 bit
//     pattern. No host-endian memcpy is used on the wire path.
//   * frames.size() must be 1..kMaxCapturePackFrames (matching the
//     staging block cap). A too-small output is `capacity`, any other
//     size mismatch is `bad_size`.
//   * The input and output memory ranges must not overlap; any overlap
//     (including identical in-place spans) is rejected before any byte
//     is written. Adjacent half-open spans (end == other begin) are
//     legal. Both spans must be valid memory ranges; overlap is a
//     std::less total-order comparison of their byte endpoints.
//   * Every l/r sample must be finite. Quiet and signaling NaN,
//     infinities, +/-FLT_MAX, subnormals and both signed zeros are
//     distinguished by bit pattern: all finite values (including legal
//     silence) are preserved bit-exactly; non-finite values are
//     rejected with the first offending frame/channel.
//   * Validation is complete before writing, so any rejection leaves
//     the entire output span byte-for-byte untouched (no partial pack).
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <vector>

#include "audio/effects.hpp"
#include "audio/multitrack.hpp"
#include "audio/multitrack_assembler.hpp"
#include "audio/multitrack_staging.hpp"
#include "audio/multitrack_take.hpp"
#include "audio/take_authorization.hpp"

namespace fw::test {

inline constexpr std::size_t kCaptureBytesPerFrame = 8; // stereo float32
inline constexpr std::uint32_t kMaxCapturePackFrames = 4096;

enum class FramePackError {
    none = 0,
    bad_size,
    capacity,
    overlap,
    non_finite,
};

inline constexpr std::string_view framePackErrorName(FramePackError error) noexcept {
    switch (error) {
        case FramePackError::none: return "none";
        case FramePackError::bad_size: return "bad_size";
        case FramePackError::capacity: return "capacity";
        case FramePackError::overlap: return "overlap";
        case FramePackError::non_finite: return "non_finite";
    }
    return "unknown";
}

struct FramePackResult {
    bool ok = false;
    FramePackError error = FramePackError::none;
    std::size_t packedBytes = 0;
    std::size_t frameIndex = 0;   // First offending frame for non_finite.
    std::uint32_t channelIndex = 0; // 0 = left, 1 = right.
};

// Explicit mapping from a capture-relative block offset to the absolute
// frame interval recorded by the WAV fwck origin metadata. All sums are
// computed in 64 bits: the absolute half-open interval [begin, end)
// must stay within the uint32 frame space (begin <= UINT32_MAX and
// end <= 2^32), matching validateWavDelivery(). The origin itself is
// caller-declared metadata, not proof of a hardware clock or source.
enum class CaptureFrameMapError {
    none = 0,
    absolute_overflow,
};

inline constexpr std::string_view captureFrameMapErrorName(
    CaptureFrameMapError error) noexcept {
    switch (error) {
        case CaptureFrameMapError::none: return "none";
        case CaptureFrameMapError::absolute_overflow: return "absolute_overflow";
    }
    return "unknown";
}

struct CaptureFrameMapping {
    bool ok = false;
    CaptureFrameMapError error = CaptureFrameMapError::none;
    std::uint64_t absoluteFirstFrame = 0;
    std::uint64_t absoluteEndFrame = 0; // Exclusive, <= 2^32 when ok.
};

inline CaptureFrameMapping mapCaptureRelativeFrameRange(
    std::uint32_t originFrame, std::uint32_t relativeFirstFrame,
    std::uint32_t count) noexcept {
    CaptureFrameMapping out;
    const std::uint64_t begin =
        static_cast<std::uint64_t>(originFrame) + static_cast<std::uint64_t>(relativeFirstFrame);
    const std::uint64_t end = begin + static_cast<std::uint64_t>(count);
    if (begin > std::numeric_limits<std::uint32_t>::max() ||
        end > (std::uint64_t{1} << 32)) {
        out.error = CaptureFrameMapError::absolute_overflow;
        return out;
    }
    out.ok = true;
    out.error = CaptureFrameMapError::none;
    out.absoluteFirstFrame = begin;
    out.absoluteEndFrame = end;
    return out;
}

namespace capture_seam_detail {

// The wire format is exactly IEEE-754 binary32 little-endian; reject
// any build where float is not that 32-bit format before packing.
static_assert(sizeof(float) == sizeof(std::uint32_t),
              "capture seam requires 32-bit float samples");
static_assert(std::numeric_limits<float>::is_iec559 &&
                  std::numeric_limits<float>::radix == 2 &&
                  std::numeric_limits<float>::digits == 24,
              "capture seam requires IEEE-754 binary32 float");

// Half-open overlap for two valid byte spans. Pointer endpoints are
// compared with std::less's strict total order (the same portable
// pattern used by the audio span checks), never integer address
// arithmetic, so a wrapped uintptr sum cannot hide an overlap.
inline bool byteRangesOverlap(const void* left, std::size_t leftBytes,
                              const void* right, std::size_t rightBytes) noexcept {
    if (leftBytes == 0 || rightBytes == 0) return false;
    const auto* const leftFirst = static_cast<const std::uint8_t*>(left);
    const auto* const rightFirst = static_cast<const std::uint8_t*>(right);
    const auto* const leftEnd = leftFirst + leftBytes;
    const auto* const rightEnd = rightFirst + rightBytes;
    const std::less<const std::uint8_t*> less;
    return less(leftFirst, rightEnd) && less(rightFirst, leftEnd);
}

inline void putFloat32LE(std::uint8_t* output, float value) noexcept {
    const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
    output[0] = static_cast<std::uint8_t>(bits & 0xFFu);
    output[1] = static_cast<std::uint8_t>((bits >> 8) & 0xFFu);
    output[2] = static_cast<std::uint8_t>((bits >> 16) & 0xFFu);
    output[3] = static_cast<std::uint8_t>((bits >> 24) & 0xFFu);
}

// Internal finite scan shared by the public packer and the whole-batch
// producer validation. Returns true at the first offending sample.
inline bool findNonFinite(std::span<const fw::Frame> frames, std::size_t& frameIndex,
                          std::uint32_t& channelIndex) noexcept {
    for (std::size_t i = 0; i < frames.size(); ++i) {
        if (!std::isfinite(frames[i].l)) {
            frameIndex = i;
            channelIndex = 0;
            return true;
        }
        if (!std::isfinite(frames[i].r)) {
            frameIndex = i;
            channelIndex = 1;
            return true;
        }
    }
    return false;
}

// Internal write-only LE transform. Callers must have already validated
// shape/capacity/overlap/finiteness for these exact spans. It is not a
// public pack entry point: packStereoFloat32LE always performs the full
// validation itself, so an external caller cannot bypass rejection by
// invoking this detail helper, and the producer reaches it only after a
// complete whole-batch validation.
inline void packValidatedFramesLE(std::span<const fw::Frame> frames,
                                  std::span<std::uint8_t> output) noexcept {
    for (std::size_t i = 0; i < frames.size(); ++i) {
        std::uint8_t* const slot = output.data() + i * kCaptureBytesPerFrame;
        putFloat32LE(slot, frames[i].l);
        putFloat32LE(slot + 4, frames[i].r);
    }
}

} // namespace capture_seam_detail

inline FramePackResult packStereoFloat32LE(std::span<const fw::Frame> frames,
                                           std::span<std::uint8_t> output) noexcept {
    FramePackResult result;
    if (frames.empty() || frames.size() > kMaxCapturePackFrames) {
        result.error = FramePackError::bad_size;
        return result;
    }
    const std::size_t expected = frames.size() * kCaptureBytesPerFrame;
    if (output.size() < expected) {
        result.error = FramePackError::capacity;
        return result;
    }
    if (output.size() != expected) {
        result.error = FramePackError::bad_size;
        return result;
    }
    if (capture_seam_detail::byteRangesOverlap(frames.data(), frames.size() * sizeof(fw::Frame),
                                               output.data(), output.size())) {
        result.error = FramePackError::overlap;
        return result;
    }
    std::size_t frameIndex = 0;
    std::uint32_t channelIndex = 0;
    if (capture_seam_detail::findNonFinite(frames, frameIndex, channelIndex)) {
        result.error = FramePackError::non_finite;
        result.frameIndex = frameIndex;
        result.channelIndex = channelIndex;
        return result;
    }
    capture_seam_detail::packValidatedFramesLE(frames, output);
    result.ok = true;
    result.error = FramePackError::none;
    result.packedBytes = expected;
    return result;
}

// ---- Small same-clock synthetic block producer -------------------------
//
// A complete batch is one ordered set of Frame spans for the exact
// reviewed roster and one shared (ticket, clock domain, firstFrame,
// count) interval. Unlike calling SameClockStemAssembler::accept()
// chunk by chunk, this producer validates the whole batch before it
// touches the assembler: role order/count, per-track shape, duplicate
// or overlapping source views, finite samples, mute span shape and the
// next expected frame interval are all checked first, then every track
// is packed through the strict
// little-endian packer into producer-owned pre-allocated buffers, and
// only then are the chunks passed to the existing assembler in roster
// order. A validation rejection is therefore non-mutating: no chunk
// is stored in the assembler and nothing is enqueued.
//
// Construction (control period) allocates one fixed byte buffer per
// track slot; pushBlock() allocates nothing, takes no locks, opens no
// sink and does no I/O. It is synchronous, like the assembler and
// staging it feeds: this is NOT a non-blocking, hard-realtime or
// scheduling-latency claim. The caller owns the source Frame spans
// for the entire synchronous pushBlock() call and must not mutate or
// invalidate them until it returns (validation, transform and the
// assembler copy all happen inside that call; there is no async
// snapshot). The ticket/domain/roster/origin are caller assertions, not
// proof of a real shared hardware clock, ordered roster or artifact
// provenance beyond the existing assembler/coordinator/readback gates.
enum class CaptureProducerPhase { idle, open, stopped, failed };

enum class CaptureBlockError {
    none = 0,
    wrong_state,
    stale_ticket,
    untrusted_clock_domain,
    wrong_clock_domain,
    roster_mismatch, // Batch count/order/kind differs from the bound roster.
    bad_shape,       // Per-track frame length or mute span length mismatch.
    duplicate_view,  // Two track blocks point at overlapping source views.
    non_finite,      // A source sample is NaN/inf, with track/frame/channel.
    wrong_frame_range,
    pack_error,
    staging_full,
    staging_error,
    assembler_rejected,
    absolute_range_overflow, // Declared origin + relative offset + count past uint32 frames.
};

inline constexpr std::string_view captureBlockErrorName(CaptureBlockError error) noexcept {
    switch (error) {
        case CaptureBlockError::none: return "none";
        case CaptureBlockError::wrong_state: return "wrong_state";
        case CaptureBlockError::stale_ticket: return "stale_ticket";
        case CaptureBlockError::untrusted_clock_domain: return "untrusted_clock_domain";
        case CaptureBlockError::wrong_clock_domain: return "wrong_clock_domain";
        case CaptureBlockError::roster_mismatch: return "roster_mismatch";
        case CaptureBlockError::bad_shape: return "bad_shape";
        case CaptureBlockError::duplicate_view: return "duplicate_view";
        case CaptureBlockError::non_finite: return "non_finite";
        case CaptureBlockError::wrong_frame_range: return "wrong_frame_range";
        case CaptureBlockError::pack_error: return "pack_error";
        case CaptureBlockError::staging_full: return "staging_full";
        case CaptureBlockError::staging_error: return "staging_error";
        case CaptureBlockError::assembler_rejected: return "assembler_rejected";
        case CaptureBlockError::absolute_range_overflow: return "absolute_range_overflow";
    }
    return "unknown";
}

struct CaptureTrackBlock {
    take_authorization::TrackKind kind = take_authorization::TrackKind::Programme;
    std::span<const fw::Frame> frames{};
};

struct CaptureBlockResult {
    bool ok = false;
    CaptureBlockError error = CaptureBlockError::none;
    bool committed = false; // Complete batch enqueued once.
    std::size_t trackIndex = 0;
    std::size_t frameIndex = 0;
    std::uint32_t channelIndex = 0;
};

class SameClockSyntheticBlockProducer {
public:
    explicit SameClockSyntheticBlockProducer(multitrack_assembler::SameClockStemAssembler& assembler)
        : assembler_(assembler) {
        if (assembler.bytesPerFrame() != kCaptureBytesPerFrame) {
            throw std::invalid_argument("capture producer requires stereo float32 frames");
        }
        framesPerBlock_ = assembler.framesPerBlock();
        const std::size_t bytes =
            static_cast<std::size_t>(framesPerBlock_) * kCaptureBytesPerFrame;
        for (auto& buffer : buffers_) buffer.assign(bytes, 0);
    }
    SameClockSyntheticBlockProducer(const SameClockSyntheticBlockProducer&) = delete;
    SameClockSyntheticBlockProducer& operator=(const SameClockSyntheticBlockProducer&) = delete;
    SameClockSyntheticBlockProducer(SameClockSyntheticBlockProducer&&) = delete;
    SameClockSyntheticBlockProducer& operator=(SameClockSyntheticBlockProducer&&) = delete;

    CaptureProducerPhase phase() const noexcept { return phase_; }
    std::uint32_t framesPerBlock() const noexcept { return framesPerBlock_; }
    std::uint32_t expectedFirstFrame() const noexcept { return expectedFirstFrame_; }
    std::span<const take_authorization::TakeTrack> roster() const noexcept {
        return std::span<const take_authorization::TakeTrack>(roster_.data(), trackCount_);
    }

    // Control period only: freeze the same reviewed roster, generation,
    // ticket and trusted clock domain accepted by the existing
    // assembler. Delegates the actual authorization to assembler.bind()
    // and keeps no new trust path; any failure changes nothing.
    bool bind(std::uint64_t generation, take_authorization::TakeTicket ticket,
              multitrack_assembler::ClockDomain domain,
              std::span<const take_authorization::TakeTrack> roster) noexcept {
        if (phase_ != CaptureProducerPhase::idle) return false;
        if (!assembler_.bind(generation, ticket, domain, roster)) return false;
        trackCount_ = roster.size();
        for (std::size_t i = 0; i < trackCount_; ++i) roster_[i] = roster[i];
        generation_ = generation;
        ticket_ = ticket;
        domain_ = domain;
        expectedFirstFrame_ = 0;
        hasOriginFrame_ = false;
        originFrame_ = 0;
        phase_ = CaptureProducerPhase::open;
        return true;
    }

    // Optional control-period declaration of the WAV fwck origin frame
    // that anchors relative capture block 0. Only accepted on an open
    // producer before its first block; the origin is caller-asserted
    // metadata, not a clock or authorization proof. When declared,
    // pushBlock() maps firstFrame/count against it with
    // mapCaptureRelativeFrameRange() and rejects an out-of-range batch
    // before packing or touching the assembler, so the rejection
    // consumes no block.
    bool setOriginFrame(std::uint32_t originFrame) noexcept {
        if (phase_ != CaptureProducerPhase::open || expectedFirstFrame_ != 0 ||
            hasOriginFrame_)
            return false;
        hasOriginFrame_ = true;
        originFrame_ = originFrame;
        return true;
    }

    // Validate one complete batch first, pack all tracks into the
    // pre-allocated buffers, then pass the chunks to the existing
    // assembler in roster order. All rejections before the assembler
    // loop leave both the assembler and staging untouched; any
    // assembler/staging rejection fails this producer closed.
    CaptureBlockResult pushBlock(take_authorization::TakeTicket ticket,
                                 multitrack_assembler::ClockDomain domain,
                                 std::span<const CaptureTrackBlock> batch,
                                 std::uint32_t firstFrame, std::uint32_t count,
                                 std::span<const bool> muted = {}) noexcept {
        using take_authorization::isValidTrackKind;
        CaptureBlockResult result;
        const auto fail = [&](CaptureBlockError error, std::size_t track = 0,
                              std::size_t frame = 0, std::uint32_t channel = 0) {
            result.ok = false;
            result.error = error;
            result.committed = false;
            result.trackIndex = track;
            result.frameIndex = frame;
            result.channelIndex = channel;
            return result;
        };
        if (phase_ != CaptureProducerPhase::open) return fail(CaptureBlockError::wrong_state);
        if (ticket != ticket_) return fail(CaptureBlockError::stale_ticket);
        if (!domain.trusted) return fail(CaptureBlockError::untrusted_clock_domain);
        if (domain.id != domain_.id) return fail(CaptureBlockError::wrong_clock_domain);

        if (batch.size() != trackCount_) return fail(CaptureBlockError::roster_mismatch);
        for (std::size_t i = 0; i < trackCount_; ++i) {
            if (!isValidTrackKind(batch[i].kind) || batch[i].kind != roster_[i].kind)
                return fail(CaptureBlockError::roster_mismatch, i);
        }
        if (count == 0 || count > kMaxCapturePackFrames)
            return fail(CaptureBlockError::bad_shape);
        for (std::size_t i = 0; i < trackCount_; ++i) {
            if (batch[i].frames.size() != count)
                return fail(CaptureBlockError::bad_shape, i);
        }
        if (!muted.empty() && muted.size() != trackCount_)
            return fail(CaptureBlockError::bad_shape);
        // Distinct output identities must not alias one source view;
        // equal content in separate spans (legal silence) stays legal.
        // This is a strict R&D model rule, not a production requirement:
        // production may legally route one tap/buffer to several tracks.
        for (std::size_t i = 0; i < trackCount_; ++i) {
            for (std::size_t j = 0; j < i; ++j) {
                if (capture_seam_detail::byteRangesOverlap(
                        batch[j].frames.data(), batch[j].frames.size() * sizeof(fw::Frame),
                        batch[i].frames.data(), batch[i].frames.size() * sizeof(fw::Frame)))
                    return fail(CaptureBlockError::duplicate_view, i);
            }
        }

        // Validate every sample of every track before packing or
        // touching the assembler; a bad last track therefore cannot
        // leave an earlier track partially submitted.
        for (std::size_t i = 0; i < trackCount_; ++i) {
            std::size_t badFrame = 0;
            std::uint32_t badChannel = 0;
            if (capture_seam_detail::findNonFinite(batch[i].frames, badFrame, badChannel))
                return fail(CaptureBlockError::non_finite, i, badFrame, badChannel);
        }

        if (count != framesPerBlock_ || firstFrame != expectedFirstFrame_ ||
            firstFrame > kMultiTrackCapacityFrames - count)
            return fail(CaptureBlockError::wrong_frame_range);
        if (hasOriginFrame_) {
            const auto mapped =
                mapCaptureRelativeFrameRange(originFrame_, firstFrame, count);
            if (!mapped.ok)
                return fail(CaptureBlockError::absolute_range_overflow);
        }

        // The whole batch is validated above, so write each track through
        // the private LE transform without the public packer's second
        // finite scan. Output spans are the pre-allocated producer buffers.
        const std::size_t bytes = static_cast<std::size_t>(count) * kCaptureBytesPerFrame;
        for (std::size_t i = 0; i < trackCount_; ++i) {
            capture_seam_detail::packValidatedFramesLE(
                batch[i].frames, std::span<std::uint8_t>(buffers_[i].data(), bytes));
        }

        std::array<bool, kMaxMultiTracks> muteFlags{};
        for (std::size_t i = 0; i < trackCount_; ++i)
            muteFlags[i] = muted.empty() ? false : muted[i];

        multitrack_assembler::AssemblerResult last{};
        for (std::size_t i = 0; i < trackCount_; ++i) {
            const auto accepted = assembler_.accept(
                ticket_, domain_, roster_[i].kind,
                std::span<const std::uint8_t>(buffers_[i].data(), bytes), firstFrame, count,
                muteFlags[i]);
            if (!accepted.ok) {
                phase_ = CaptureProducerPhase::failed;
                using multitrack_assembler::AssemblerError;
                switch (accepted.error) {
                    case AssemblerError::staging_full:
                        return fail(CaptureBlockError::staging_full, i);
                    case AssemblerError::staging_error:
                        return fail(CaptureBlockError::staging_error, i);
                    case AssemblerError::stale_ticket:
                        return fail(CaptureBlockError::stale_ticket, i);
                    case AssemblerError::wrong_state:
                        return fail(CaptureBlockError::wrong_state, i);
                    case AssemblerError::untrusted_clock_domain:
                        return fail(CaptureBlockError::untrusted_clock_domain, i);
                    case AssemblerError::wrong_clock_domain:
                        return fail(CaptureBlockError::wrong_clock_domain, i);
                    case AssemblerError::wrong_frame_range:
                        return fail(CaptureBlockError::wrong_frame_range, i);
                    default:
                        return fail(CaptureBlockError::assembler_rejected, i);
                }
            }
            if (i + 1 < trackCount_ && accepted.committed) {
                phase_ = CaptureProducerPhase::failed;
                return fail(CaptureBlockError::assembler_rejected, i);
            }
            last = accepted;
        }
        if (!last.ok || !last.committed) {
            phase_ = CaptureProducerPhase::failed;
            return fail(CaptureBlockError::assembler_rejected, trackCount_);
        }
        expectedFirstFrame_ = firstFrame + count;
        result.ok = true;
        result.error = CaptureBlockError::none;
        result.committed = true;
        return result;
    }

    // Producer-side drain/abort quiesce through the existing assembler.
    multitrack_assembler::AssemblerResult stop() noexcept {
        if (phase_ != CaptureProducerPhase::open)
            return multitrack_assembler::assemblerFail(
                multitrack_assembler::AssemblerError::wrong_state);
        const auto result = assembler_.stop();
        phase_ = result.ok ? CaptureProducerPhase::stopped : CaptureProducerPhase::failed;
        return result;
    }

private:
    multitrack_assembler::SameClockStemAssembler& assembler_;
    std::uint32_t framesPerBlock_ = 0;
    std::array<std::vector<std::uint8_t>, kMaxMultiTracks> buffers_{};
    std::array<take_authorization::TakeTrack, kMaxMultiTracks> roster_{};
    std::size_t trackCount_ = 0;
    std::uint64_t generation_ = 0;
    take_authorization::TakeTicket ticket_{};
    multitrack_assembler::ClockDomain domain_{};
    std::uint32_t expectedFirstFrame_ = 0;
    std::uint32_t originFrame_ = 0;
    bool hasOriginFrame_ = false;
    CaptureProducerPhase phase_ = CaptureProducerPhase::idle;
};

} // namespace fw::test
