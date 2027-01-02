// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
//
// Device-free timing check for admitting an echo-reference block alongside
// a capture block. It never touches samples, devices, files or DSP. The
// default result bypasses, and every failed check returns bypass with a
// stable reason. No AEC integration lives here.
//
// The only authorizing entry point takes the owning Admission and the
// reference block it must submit. A Decision value alone is not bound to
// a reference block, timestamp or issuer and cannot authorize timing.

#include "echo_reference_admission.hpp"

#include <cstdint>
#include <limits>

namespace fw::echo_reference_capture_timing {

using echo_reference_admission::Admission;
using echo_reference_admission::Block;
using echo_reference_admission::Decision;

inline constexpr std::int64_t maxOffsetFrames =
    static_cast<std::int64_t>(echo_reference_admission::maxBlockFrames);

enum class Reason : std::uint8_t {
    None = 0,
    Disabled,
    AdmissionDenied,
    DecisionNotBound,
    ClockMismatch,
    GenerationMismatch,
    FormatMismatch,
    FrameCountMismatch,
    OffsetUnknown,
    OffsetNegative,
    OffsetTooLarge,
    TimestampMismatch,
    TimestampOverflow,
    CaptureDisconnected,
    CaptureTimestampOverflow,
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

namespace detail {

// Pure timing alignment. Callers must only use this after the same reference
// block has been admitted by Admission::submit(). The capture block comes
// from a separate device: its connection and bounded tail are checked here,
// but its speakerId is intentionally not compared with the reference speaker
// and its identity is not authenticated by this check. A capture rejection
// never rolls back the already submitted reference or its continuity.
inline Result checkAdmittedTiming(const Block& reference, const Block& capture,
                                  const Offset& offset) noexcept {
    if (!capture.connected) return bypass(Reason::CaptureDisconnected);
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
    if (capture.timestamp > std::numeric_limits<std::uint64_t>::max() - capture.frames) {
        return bypass(Reason::CaptureTimestampOverflow);
    }
    return Result{false, Reason::None, expected};
}

} // namespace detail

// Public fail-closed entry point. The owning Admission must admit this exact
// reference block before timing is evaluated; stale Decisions are not inputs.
inline Result check(Admission& admission, const Block& reference,
                    const Block& capture, const Offset& offset) noexcept {
    const Decision decision = admission.submit(reference);
    if (!decision.allowed) return bypass(Reason::AdmissionDenied);
    return detail::checkAdmittedTiming(reference, capture, offset);
}

// Diagnostic overload only. A Decision has no reference timestamp or issuer
// binding, so it can never authorize timing. Use the Admission overload.
inline Result check(const Decision& admission, const Block&, const Block&,
                    const Offset&) noexcept {
    if (!admission.allowed) return bypass(Reason::AdmissionDenied);
    return bypass(Reason::DecisionNotBound);
}

} // namespace fw::echo_reference_capture_timing
