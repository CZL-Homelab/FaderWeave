// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::echo_reference_capture_timing. No
// devices, samples, files or DSP:
// g++ -std=c++20 -Iapps/native tests/desktop/echo_reference_capture_timing_tests.cpp
#include "audio/echo_reference_capture_timing.hpp"

#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace fw::echo_reference_admission;
using namespace fw::echo_reference_capture_timing;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

Format format() { return Format{48000, 2, SampleFormat::Float32}; }
Clock clock() { return Clock{7, 128}; }
Decision admitted() { return Decision{true, Reject::None, State::Active}; }
Block block(std::uint64_t timestamp) {
    return Block{true, 11, 3, format(), clock(), timestamp, 128};
}
Offset offset(std::int64_t frames, bool known = true) {
    return Offset{known, frames};
}

void defaultsAndAdmissionGate() {
    const Result fresh;
    check(fresh.bypass && fresh.reason == Reason::Disabled && !fresh, "default bypasses");

    const Decision denied{false, Reject::Faulted, State::Faulted};
    const auto d = check(denied, block(0), block(0), offset(0));
    check(d.bypass && d.reason == Reason::AdmissionDenied && !d, "denied admission bypasses");
}

void identityMustMatch() {
    const auto ok = check(admitted(), block(0), block(0), offset(0));
    check(!ok.bypass && ok.reason == Reason::None && ok.alignedTimestamp == 0, "baseline aligned");

    Block ref = block(0);
    Block cap = block(0);
    cap.clock.domain = 8;
    check(check(admitted(), ref, cap, offset(0)).reason == Reason::ClockMismatch, "clock mismatch");

    cap = block(0);
    cap.generation = 4;
    check(check(admitted(), ref, cap, offset(0)).reason == Reason::GenerationMismatch,
          "generation mismatch");

    cap = block(0);
    cap.format.channels = 1;
    check(check(admitted(), ref, cap, offset(0)).reason == Reason::FormatMismatch,
          "format mismatch");

    cap = block(0);
    cap.frames = 64;
    check(check(admitted(), ref, cap, offset(0)).reason == Reason::FrameCountMismatch,
          "frame count mismatch");
}

void offsetMustBeKnownNonNegativeBounded() {
    const auto unknown = check(admitted(), block(0), block(0), offset(0, false));
    check(unknown.bypass && unknown.reason == Reason::OffsetUnknown, "unknown offset");

    const auto negative = check(admitted(), block(0), block(0), offset(-1));
    check(negative.bypass && negative.reason == Reason::OffsetNegative, "negative offset");

    const auto large = check(admitted(), block(0), block(0), offset(maxOffsetFrames + 1));
    check(large.bypass && large.reason == Reason::OffsetTooLarge, "oversize offset");

    const auto edgeRef = block(100);
    const auto edgeCap = block(100 + static_cast<std::uint64_t>(maxOffsetFrames));
    const auto edge = check(admitted(), edgeRef, edgeCap, offset(maxOffsetFrames));
    check(!edge.bypass && edge.reason == Reason::None, "boundary offset admitted");
}

void timestampsMustMatchWithoutOverflow() {
    const auto positive = check(admitted(), block(100), block(228), offset(128));
    check(!positive.bypass && positive.reason == Reason::None
              && positive.alignedTimestamp == 228,
          "positive offset aligns");

    const auto mismatch = check(admitted(), block(100), block(229), offset(128));
    check(mismatch.bypass && mismatch.reason == Reason::TimestampMismatch, "timestamp mismatch");

    const auto max = std::numeric_limits<std::uint64_t>::max();
    const auto overflow = check(admitted(), block(max), block(0), offset(1));
    check(overflow.bypass && overflow.reason == Reason::TimestampOverflow, "addition overflow");

    const auto nearMax = check(admitted(), block(max - 64), block(0), offset(128));
    check(nearMax.bypass && nearMax.reason == Reason::TimestampOverflow, "near-max overflow");
}
} // namespace

int main() {
    defaultsAndAdmissionGate();
    identityMustMatch();
    offsetMustBeKnownNonNegativeBounded();
    timestampsMustMatchWithoutOverflow();
    std::cout << "echo_reference_capture_timing_tests: ok\n";
    return 0;
}
