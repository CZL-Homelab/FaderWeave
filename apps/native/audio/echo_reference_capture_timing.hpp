// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
//
// Device-free timing check for admitting an echo-reference block alongside
// a capture block. It never touches samples, devices, files or DSP. The
// default result bypasses, and every failed check returns bypass with a
// stable reason. No AEC integration lives here.

#include "echo_reference_admission.hpp"

#include <cstdint>
#include <limits>

namespace fw::echo_reference_capture_timing {

using echo_reference_admission::Block;
using echo_reference_admission::Decision;

inline constexpr std::int64_t maxOffsetFrames =
    static_cast<std::int64_t>(echo_reference_admission::maxBlockFrames);

enum class Reason : std::uint8_t {
    None = 0,
    Disabled,
    AdmissionDenied,
    ClockMismatch,
    GenerationMismatch,
    FormatMismatch,
    FrameCountMismatch,
    OffsetUnknown,
    OffsetNegative,
    OffsetTooLarge,
    TimestampMismatch,
    TimestampOverflow,
};

struct Offset {
    bool known = false;
    std::int64_t frames = 0;
    bool operator==(const Offset&) const = default;
};

struct Result {
    bool bypass = true;
    Reason reason = Reason::Disabled;
    std::uint64_t alignedTimestamp = 0;
    explicit operator bool() const noexcept { return !bypass; }
};

inline constexpr Result bypass(Reason reason) noexcept {
    return Result{true, reason, 0};
}

inline Result check(const Decision& admission, const Block& reference,
                    const Block& capture, const Offset& offset) noexcept {
    if (!admission.allowed) return bypass(Reason::AdmissionDenied);
    if (!(reference.clock == capture.clock)) return bypass(Reason::ClockMismatch);
    if (reference.generation != capture.generation) {
        return bypass(Reason::GenerationMismatch);
    }
    if (!(reference.format == capture.format)) return bypass(Reason::FormatMismatch);
    if (reference.frames != capture.frames) return bypass(Reason::FrameCountMismatch);
    if (!offset.known) return bypass(Reason::OffsetUnknown);
    if (offset.frames < 0) return bypass(Reason::OffsetNegative);
    if (offset.frames > maxOffsetFrames) return bypass(Reason::OffsetTooLarge);

    const auto shift = static_cast<std::uint64_t>(offset.frames);
    if (reference.timestamp > std::numeric_limits<std::uint64_t>::max() - shift) {
        return bypass(Reason::TimestampOverflow);
    }
    const auto expected = reference.timestamp + shift;
    if (expected != capture.timestamp) return bypass(Reason::TimestampMismatch);
    return Result{false, Reason::None, expected};
}

} // namespace fw::echo_reference_capture_timing
