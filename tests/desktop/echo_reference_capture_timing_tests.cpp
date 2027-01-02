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
Binding binding() { return Binding{11, 3, format(), clock()}; }
Block block(std::uint64_t timestamp) {
    return Block{true, 11, 3, format(), clock(), timestamp, 128};
}
Offset offset(std::int64_t frames, bool known = true) {
    return Offset{known, frames};
}
Admission boundAdmission() {
    Admission admission;
    check(admission.bind(binding()) == Reject::None, "test bind");
    return admission;
}

void defaultsAndAdmissionGate() {
    const Result fresh;
    check(fresh.bypass && fresh.reason == Reason::Disabled && !fresh, "default bypasses");

    Admission off;
    const auto d = check(off, block(0), block(0), offset(0));
    check(d.bypass && d.reason == Reason::AdmissionDenied && !d, "off admission bypasses");

    const Decision denied{false, Reject::Faulted, State::Faulted};
    const auto previous = check(denied, block(0), block(0), offset(0));
    check(previous.bypass && previous.reason == Reason::AdmissionDenied && !previous,
          "denied decision bypasses");
}

void identityMustMatch() {
    {
        auto a = boundAdmission();
        const auto ok = check(a, block(0), block(0), offset(0));
        check(!ok.bypass && ok.reason == Reason::None && ok.alignedTimestamp == 0,
              "baseline aligned");
    }

    Block ref = block(0);
    Block cap = block(0);
    cap.clock.domain = 8;
    {
        auto a = boundAdmission();
        check(check(a, ref, cap, offset(0)).reason == Reason::ClockMismatch, "clock mismatch");
    }

    cap = block(0);
    cap.generation = 4;
    {
        auto a = boundAdmission();
        check(check(a, ref, cap, offset(0)).reason == Reason::GenerationMismatch,
              "generation mismatch");
    }

    cap = block(0);
    cap.format.channels = 1;
    {
        auto a = boundAdmission();
        check(check(a, ref, cap, offset(0)).reason == Reason::FormatMismatch, "format mismatch");
    }

    cap = block(0);
    cap.frames = 64;
    {
        auto a = boundAdmission();
        check(check(a, ref, cap, offset(0)).reason == Reason::FrameCountMismatch,
              "frame count mismatch");
    }

    cap = block(0);
    cap.speakerId = 99;
    {
        auto a = boundAdmission();
        const auto other = check(a, ref, cap, offset(0));
        check(!other.bypass && other.reason == Reason::None,
              "capture speaker id is a separate device and is not compared");
    }
}

void explicitCaptureBindingIdentity() {
    // Same clock, different capture speaker ID from the reference is valid.
    {
        auto a = boundAdmission();
        const Binding capBinding{22, 3, format(), clock()};
        Block ref = block(128);
        Block cap = block(256);
        cap.speakerId = 22;
        const auto ok = check(a, ref, cap, capBinding, offset(128));
        check(!ok.bypass && ok.reason == Reason::None && ok.alignedTimestamp == 256,
              "different capture id aligns with matching capture binding");
    }

    // A capture block whose speaker ID differs from its binding, or a zero
    // binding ID, is rejected while the submitted reference stays active.
    {
        auto a = boundAdmission();
        const Binding capBinding{22, 3, format(), clock()};
        Block cap = block(0);
        cap.speakerId = 33;
        const auto wrong = check(a, block(0), cap, capBinding, offset(0));
        check(wrong.bypass && wrong.reason == Reason::CaptureSpeakerMismatch && !wrong,
              "wrong capture id rejected");
        check(a.state() == State::Active, "wrong capture id keeps reference active");

        Binding zero = capBinding;
        zero.speakerId = 0;
        Block zeroCap = block(128);
        zeroCap.speakerId = 0;
        const auto invalid = check(a, block(128), zeroCap, zero, offset(0));
        check(invalid.bypass && invalid.reason == Reason::CaptureBindingInvalid,
              "zero capture binding id rejected");
        check(a.state() == State::Active, "invalid capture binding keeps reference active");

        Block next = block(256);
        Block nextCap = block(256);
        nextCap.speakerId = 22;
        const auto recovered = check(a, next, nextCap, capBinding, offset(0));
        check(!recovered.bypass && recovered.reason == Reason::None
                  && recovered.alignedTimestamp == 256,
              "reference continuity survives capture binding rejection");
    }

    // After a generation switch, an old capture Binding is rejected.
    {
        auto a = boundAdmission();
        Binding newer = binding();
        newer.generation = 4;
        check(a.bind(newer) == Reject::None, "newer generation bind for capture test");

        const Binding oldCapture{22, 3, format(), clock()};
        Block ref = block(0);
        ref.generation = 4;
        Block cap = block(0);
        cap.speakerId = 22;
        cap.generation = 4;
        const auto stale = check(a, ref, cap, oldCapture, offset(0));
        check(stale.bypass && stale.reason == Reason::GenerationMismatch && !stale,
              "old capture binding rejected after generation switch");
        check(a.state() == State::Active, "stale capture binding keeps new reference active");

        const Binding newCapture{22, 4, format(), clock()};
        Block next = block(128);
        next.generation = 4;
        Block nextCap = block(128);
        nextCap.speakerId = 22;
        nextCap.generation = 4;
        const auto recovered = check(a, next, nextCap, newCapture, offset(0));
        check(!recovered.bypass && recovered.reason == Reason::None
                  && recovered.alignedTimestamp == 128,
              "new capture binding aligns after generation switch");
    }
}

void offsetMustBeKnownNonNegativeBounded() {
    {
        auto a = boundAdmission();
        const auto unknown = check(a, block(0), block(0), offset(0, false));
        check(unknown.bypass && unknown.reason == Reason::OffsetUnknown, "unknown offset");
    }
    {
        auto a = boundAdmission();
        const auto negative = check(a, block(0), block(0), offset(-1));
        check(negative.bypass && negative.reason == Reason::OffsetNegative, "negative offset");
    }
    {
        auto a = boundAdmission();
        const auto large = check(a, block(0), block(0), offset(maxOffsetFrames + 1));
        check(large.bypass && large.reason == Reason::OffsetTooLarge, "oversize offset");
    }
    {
        auto a = boundAdmission();
        const auto edgeRef = block(128);
        const auto edgeCap = block(128 + static_cast<std::uint64_t>(maxOffsetFrames));
        const auto edge = check(a, edgeRef, edgeCap, offset(maxOffsetFrames));
        check(!edge.bypass && edge.reason == Reason::None, "boundary offset admitted");
    }
}

void timestampsMustMatchWithoutOverflow() {
    {
        auto a = boundAdmission();
        const auto positive = check(a, block(128), block(256), offset(128));
        check(!positive.bypass && positive.reason == Reason::None
                  && positive.alignedTimestamp == 256,
              "positive offset aligns");
    }
    {
        auto a = boundAdmission();
        const auto mismatch = check(a, block(128), block(257), offset(128));
        check(mismatch.bypass && mismatch.reason == Reason::TimestampMismatch,
              "timestamp mismatch");
    }

    const auto max = std::numeric_limits<std::uint64_t>::max();
    const auto lastAligned = (max / 128) * 128;
    const auto admittedNearMax = lastAligned - 128;
    {
        auto a = boundAdmission();
        const auto overflow = check(a, block(admittedNearMax), block(0), offset(256));
        check(overflow.bypass && overflow.reason == Reason::TimestampOverflow,
              "addition overflow");
    }
    {
        auto a = boundAdmission();
        const auto overflow = check(a, block(admittedNearMax), block(0), offset(maxOffsetFrames));
        check(overflow.bypass && overflow.reason == Reason::TimestampOverflow,
              "large offset overflow");
    }
    {
        auto a = boundAdmission();
        const auto tailRef = lastAligned - 128;
        const auto tailOverflow = check(a, block(tailRef), block(lastAligned), offset(128));
        check(tailOverflow.bypass
                  && tailOverflow.reason == Reason::CaptureTimestampOverflow
                  && !tailOverflow,
              "capture tail overflow");
        check(a.state() == State::Active, "tail overflow keeps submitted reference active");

        Binding newer = binding();
        newer.generation = 4;
        check(a.bind(newer) == Reject::None, "newer generation bind after tail overflow");
        Block nextRef = block(0);
        nextRef.generation = 4;
        Block nextCap = block(0);
        nextCap.generation = 4;
        const auto recovered = check(a, nextRef, nextCap, offset(0));
        check(!recovered.bypass && recovered.reason == Reason::None
                  && recovered.alignedTimestamp == 0,
              "normal reference recovers after tail overflow");
    }
}

void oldDecisionReplayCannotAuthorize() {
    auto a = boundAdmission();
    const Decision old = a.submit(block(0));
    check(old.allowed, "old decision admitted baseline");

    // The old Decision alone cannot license an unsubmitted reference block,
    // even when its timestamp and offset would otherwise align.
    const auto replay = check(old, block(128), block(128), offset(0));
    check(replay.bypass && replay.reason == Reason::DecisionNotBound && !replay,
          "old decision is diagnostic only");

    // A consumed timestamp is rejected by the real Admission path.
    const auto duplicate = check(a, block(0), block(0), offset(0));
    check(duplicate.bypass && duplicate.reason == Reason::AdmissionDenied,
          "old reference replay rejected");
    check(a.state() == State::Active, "duplicate rejection does not fault active stream");

    const auto next = check(a, block(128), block(128), offset(0));
    check(!next.bypass && next.reason == Reason::None && next.alignedTimestamp == 128,
          "next aligned block admitted");
}

void disconnectFailsClosed() {
    auto a = boundAdmission();
    const Decision old = a.submit(block(0));
    check(old.allowed, "disconnect fixture admitted");

    Block lost = block(128);
    lost.connected = false;
    const auto d = check(a, lost, block(128), offset(0));
    check(d.bypass && d.reason == Reason::AdmissionDenied, "disconnect bypasses");
    check(a.state() == State::Faulted, "disconnect faults admission");

    const auto after = check(a, block(128), block(128), offset(0));
    check(after.bypass && after.reason == Reason::AdmissionDenied, "faulted admission bypasses");
    const auto stale = check(old, block(128), block(128), offset(0));
    check(stale.bypass && stale.reason == Reason::DecisionNotBound,
          "old decision cannot recover after disconnect");
}

void disconnectedCaptureKeepsSubmittedReference() {
    auto a = boundAdmission();
    Block lostCap = block(0);
    lostCap.connected = false;
    const auto d = check(a, block(0), lostCap, offset(0));
    check(d.bypass && d.reason == Reason::CaptureDisconnected && !d,
          "disconnected capture bypasses");
    check(a.state() == State::Active, "capture disconnect does not fault reference admission");

    const auto next = check(a, block(128), block(128), offset(0));
    check(!next.bypass && next.reason == Reason::None && next.alignedTimestamp == 128,
          "normal reference recovers after capture disconnect");
}

void duplicateTimestampFailsClosed() {
    auto a = boundAdmission();
    const auto first = check(a, block(0), block(0), offset(0));
    check(!first.bypass && first.reason == Reason::None, "first block aligned");

    const auto duplicate = check(a, block(0), block(256), offset(256));
    check(duplicate.bypass && duplicate.reason == Reason::AdmissionDenied,
          "duplicate timestamp bypasses before timing");
    check(a.state() == State::Active, "duplicate stamp keeps active state");

    const auto next = check(a, block(128), block(256), offset(128));
    check(!next.bypass && next.reason == Reason::None && next.alignedTimestamp == 256,
          "stream recovers after duplicate rejection");
}

void normalAlignmentThroughAdmission() {
    auto a = boundAdmission();
    const auto aligned = check(a, block(128), block(256), offset(128));
    check(!aligned.bypass && aligned.reason == Reason::None
              && aligned.alignedTimestamp == 256,
          "normal alignment through admission");
    check(a.state() == State::Active, "admission active after alignment");
}
} // namespace

int main() {
    defaultsAndAdmissionGate();
    identityMustMatch();
    explicitCaptureBindingIdentity();
    offsetMustBeKnownNonNegativeBounded();
    timestampsMustMatchWithoutOverflow();
    oldDecisionReplayCannotAuthorize();
    disconnectFailsClosed();
    disconnectedCaptureKeepsSubmittedReference();
    duplicateTimestampFailsClosed();
    normalAlignmentThroughAdmission();
    std::cout << "echo_reference_capture_timing_tests: ok\n";
    return 0;
}
