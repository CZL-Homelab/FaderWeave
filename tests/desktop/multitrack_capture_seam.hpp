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
//   * The input and output memory ranges must not overlap; an alias is
//     rejected before any byte is written.
//   * Every l/r sample must be finite. Quiet and signaling NaN,
//     infinities, +/-FLT_MAX, subnormals and both signed zeros are
//     distinguished by bit pattern: all finite values (including legal
//     silence) are preserved bit-exactly; non-finite values are
//     rejected with the first offending frame/channel.
//   * Validation is complete before writing, so any rejection leaves
//     the entire output span byte-for-byte untouched (no partial pack).
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "audio/effects.hpp"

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

namespace capture_seam_detail {

inline bool byteRangesOverlap(const void* left, std::size_t leftBytes,
                              const void* right, std::size_t rightBytes) noexcept {
    if (leftBytes == 0 || rightBytes == 0) return false;
    const auto leftBegin = reinterpret_cast<std::uintptr_t>(left);
    const auto leftEnd = leftBegin + leftBytes;
    const auto rightBegin = reinterpret_cast<std::uintptr_t>(right);
    const auto rightEnd = rightBegin + rightBytes;
    return leftBegin < rightEnd && rightBegin < leftEnd;
}

inline void putFloat32LE(std::uint8_t* output, float value) noexcept {
    const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
    output[0] = static_cast<std::uint8_t>(bits & 0xFFu);
    output[1] = static_cast<std::uint8_t>((bits >> 8) & 0xFFu);
    output[2] = static_cast<std::uint8_t>((bits >> 16) & 0xFFu);
    output[3] = static_cast<std::uint8_t>((bits >> 24) & 0xFFu);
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
    for (std::size_t i = 0; i < frames.size(); ++i) {
        if (!std::isfinite(frames[i].l)) {
            result.error = FramePackError::non_finite;
            result.frameIndex = i;
            result.channelIndex = 0;
            return result;
        }
        if (!std::isfinite(frames[i].r)) {
            result.error = FramePackError::non_finite;
            result.frameIndex = i;
            result.channelIndex = 1;
            return result;
        }
    }
    for (std::size_t i = 0; i < frames.size(); ++i) {
        std::uint8_t* const slot = output.data() + i * kCaptureBytesPerFrame;
        capture_seam_detail::putFloat32LE(slot, frames[i].l);
        capture_seam_detail::putFloat32LE(slot + 4, frames[i].r);
    }
    result.ok = true;
    result.error = FramePackError::none;
    result.packedBytes = expected;
    return result;
}

} // namespace fw::test
