// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::echo_reference_admission. No devices,
// permissions, files, audio or cancellation: compile directly with
// g++ -std=c++20 -Iapps/native tests/desktop/echo_reference_admission_tests.cpp
#include "audio/echo_reference_admission.hpp"

#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace {
using namespace fw::echo_reference_admission;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

Format format() { return Format{48000, 2, SampleFormat::Float32}; }
Clock clock() { return Clock{7, 128}; }
Binding binding(std::uint32_t generation = 3, std::uint32_t speakerId = 11) {
    return Binding{speakerId, generation, format(), clock()};
}
Block block(std::uint64_t timestamp, std::uint32_t generation = 3,
            std::uint32_t speakerId = 11) {
    return Block{true, speakerId, generation, format(), clock(), timestamp, 128};
}

void defaultsOffAndBindValidation() {
    Admission a;
    check(a.state() == State::Off && !a.hasBinding(), "default off");
    const auto off = a.submit(block(0));
    check(!off.allowed && off.reason == Reject::Disabled && off.state == State::Off, "off rejects");
    check(a.disconnect() == Reject::Disabled && a.state() == State::Off, "off disconnect stays off");

    Binding bad = binding();
    bad.speakerId = 0;
    check(a.bind(bad) == Reject::InvalidBinding && a.state() == State::Off, "zero speaker rejected");
    bad = binding();
    bad.generation = 0;
    check(a.bind(bad) == Reject::InvalidBinding && a.state() == State::Off, "zero generation rejected");
    bad = binding();
    bad.format.sampleRate = minSampleRate - 1;
    check(a.bind(bad) == Reject::InvalidBinding && a.state() == State::Off, "low rate rejected");
    bad = binding();
    bad.format.sampleRate = maxSampleRate + 1;
    check(a.bind(bad) == Reject::InvalidBinding && a.state() == State::Off, "high rate rejected");
    bad = binding();
    bad.format.channels = 0;
    check(a.bind(bad) == Reject::InvalidBinding && a.state() == State::Off, "zero channels rejected");
    bad = binding();
    bad.format.channels = maxChannels + 1;
    check(a.bind(bad) == Reject::InvalidBinding && a.state() == State::Off, "too many channels rejected");
    bad = binding();
    bad.format.sample = SampleFormat::Unknown;
    check(a.bind(bad) == Reject::InvalidBinding && a.state() == State::Off, "unknown format rejected");
    bad = binding();
    bad.format.sample = static_cast<SampleFormat>(99);
    check(a.bind(bad) == Reject::InvalidBinding && a.state() == State::Off, "invalid format cast rejected");
    bad = binding();
    bad.clock.domain = 0;
    check(a.bind(bad) == Reject::InvalidBinding && a.state() == State::Off, "zero clock domain rejected");
    bad = binding();
    bad.clock.blockFrames = 0;
    check(a.bind(bad) == Reject::InvalidBinding && a.state() == State::Off, "zero block frames rejected");
    bad = binding();
    bad.clock.blockFrames = maxBlockFrames + 1;
    check(a.bind(bad) == Reject::InvalidBinding && a.state() == State::Off, "oversize block rejected");

    check(a.bind(binding()) == Reject::None && a.state() == State::Bound, "valid explicit bind");
    check(a.hasBinding() && a.binding() == binding(), "binding stored");
    a.disable();
    check(a.state() == State::Off && !a.hasBinding(), "disable clears binding");
    check(a.bind(binding()) == Reject::GenerationChanged && a.state() == State::Off,
          "disable retains generation high-water mark");
}

void sameGenerationAlignedSequence() {
    Admission a;
    check(a.bind(binding()) == Reject::None, "bind");
    const auto first = a.submit(block(0));
    check(first.allowed && first.reason == Reject::None && first.state == State::Active, "first block admitted");
    const auto second = a.submit(block(128));
    check(second.allowed && second.state == State::Active, "contiguous next block admitted");
    const auto third = a.submit(block(256));
    check(third.allowed, "contiguous third block admitted");
    check(a.state() == State::Active, "state active");

    // A gap rejects without advancing the expected position.
    const auto gap = a.submit(block(512));
    check(!gap.allowed && gap.reason == Reject::MisalignedBlock && gap.state == State::Active, "gap rejected");
    const auto afterGap = a.submit(block(384));
    check(afterGap.allowed, "expected position retained after gap");

    // Old/duplicate timestamps reject without rewinding the sequence.
    const auto old = a.submit(block(256));
    check(!old.allowed && old.reason == Reject::OldTimestamp && old.state == State::Active, "old timestamp rejected");
    const auto duplicate = a.submit(block(384));
    check(!duplicate.allowed && duplicate.reason == Reject::OldTimestamp, "duplicate timestamp rejected");
    check(a.submit(block(512)).allowed, "next contiguous block still admitted");

    // Unaligned timestamp and wrong block length reject without latching.
    const auto unaligned = a.submit(block(513));
    check(!unaligned.allowed && unaligned.reason == Reject::MisalignedBlock, "unaligned timestamp rejected");
    Block wrongFrames = block(640);
    wrongFrames.frames = 64;
    const auto shortBlock = a.submit(wrongFrames);
    check(!shortBlock.allowed && shortBlock.reason == Reject::MisalignedBlock, "wrong block length rejected");
    check(a.submit(block(640)).allowed, "stream continues after misaligned blocks");

    // Same-generation rebind is rejected without losing the live position.
    check(a.bind(binding()) == Reject::GenerationChanged && a.state() == State::Active,
          "same-generation rebind rejected");
    check(a.submit(block(768)).allowed, "stream survives rejected rebind");

    // A newer explicit bind starts a new epoch; old-generation blocks stay rejected.
    check(a.bind(binding(4)) == Reject::None && a.state() == State::Bound, "new-generation rebind");
    check(a.submit(block(4096, 4)).allowed, "new generation accepts new epoch start");
    const auto oldGen = a.submit(block(4224, 3));
    check(!oldGen.allowed && oldGen.reason == Reject::GenerationChanged && oldGen.state == State::Faulted,
          "old generation rejected after new bind");
    a.disable();
    check(!a.submit(block(0, 4)).allowed && a.state() == State::Off, "disabled rejects");
}

void linkAndIdentityFaults() {
    Admission a;
    check(a.bind(binding(3)) == Reject::None && a.submit(block(0, 3)).allowed, "baseline");

    // Loss of link from the block flag.
    Block lost = block(128, 3);
    lost.connected = false;
    const auto d = a.submit(lost);
    check(!d.allowed && d.reason == Reject::Disconnected && d.state == State::Faulted, "disconnect rejected");
    const auto blocked = a.submit(block(128, 3));
    check(!blocked.allowed && blocked.reason == Reject::Faulted && blocked.state == State::Faulted, "fault latches");

    // Same or older credentials cannot rebind or replay after link loss.
    check(a.bind(binding(3)) == Reject::GenerationChanged && a.state() == State::Faulted,
          "same-generation bind rejected after disconnect");
    check(a.bind(binding(2)) == Reject::GenerationChanged && a.state() == State::Faulted,
          "older-generation bind rejected after disconnect");
    check(a.submit(block(128, 3)).reason == Reject::Faulted, "old timestamp replay stays rejected");

    // Only an explicit newer generation recovers.
    check(a.bind(binding(4)) == Reject::None && a.submit(block(128, 4)).allowed,
          "newer generation recovers after disconnect");

    // Explicit disconnect notification faults an active stream.
    check(a.disconnect() == Reject::Disconnected && a.state() == State::Faulted, "explicit disconnect faults");
    check(a.submit(block(256, 4)).reason == Reject::Faulted, "faulted rejects valid block");
    check(a.bind(binding(4)) == Reject::GenerationChanged && a.state() == State::Faulted,
          "same generation cannot recover explicit disconnect");
    check(a.bind(binding(5)) == Reject::None && a.submit(block(0, 5)).allowed,
          "newer generation recovers explicit disconnect");

    // Device switch rejects and latches; explicit rebind binds the new device.
    Block switched = block(128, 5);
    switched.speakerId = 12;
    const auto ds = a.submit(switched);
    check(!ds.allowed && ds.reason == Reject::DeviceChanged && ds.state == State::Faulted, "device switch rejected");
    check(a.submit(block(128, 5)).reason == Reject::Faulted, "old device blocked after switch fault");
    Binding other = binding(6, 12);
    check(a.bind(other) == Reject::None, "new generation binds new device");
    check(a.submit(block(0, 6, 11)).reason == Reject::DeviceChanged,
          "old speaker block no longer accepted after rebind");
    Binding newerDevice = binding(7, 12);
    check(a.bind(newerDevice) == Reject::None, "rebind after old-device fault");
    Block newDevice = block(0, 7, 12);
    check(a.submit(newDevice).allowed, "explicit rebind adopts new device");

    // A block with an older or newer generation never resets the binding; a
    // newer generation block still requires an explicit bind to recover.
    const auto dgOld = a.submit(block(128, 6, 12));
    check(!dgOld.allowed && dgOld.reason == Reject::GenerationChanged && dgOld.state == State::Faulted,
          "older generation rejected");
    check(a.bind(binding(7, 12)) == Reject::GenerationChanged, "same generation cannot recover older block");
    check(a.bind(binding(8, 12)) == Reject::None && a.submit(block(0, 8, 12)).allowed,
          "newer generation recovers older block");

    Block newer = block(128, 9, 12);
    const auto dgNew = a.submit(newer);
    check(!dgNew.allowed && dgNew.reason == Reject::GenerationChanged && dgNew.state == State::Faulted,
          "newer block generation rejected");
    check(a.bind(binding(9, 12)) == Reject::None && a.submit(block(0, 9, 12)).allowed,
          "explicit bind of newer generation recovers");
}

void formatAndClockFaults() {
    Admission a;
    check(a.bind(binding(3)) == Reject::None, "bind");

    Block bad = block(0, 3);
    bad.format.channels = 1;
    auto d = a.submit(bad);
    check(!d.allowed && d.reason == Reject::FormatMismatch && d.state == State::Faulted, "wrong channels rejected");
    check(a.bind(binding(4)) == Reject::None, "recover format");

    bad = block(0, 4);
    bad.format.sampleRate = 44100;
    d = a.submit(bad);
    check(!d.allowed && d.reason == Reject::FormatMismatch && d.state == State::Faulted, "wrong rate rejected");
    check(a.bind(binding(5)) == Reject::None, "recover rate");

    bad = block(0, 5);
    bad.format.sample = SampleFormat::Int16;
    d = a.submit(bad);
    check(!d.allowed && d.reason == Reject::FormatMismatch && d.state == State::Faulted, "wrong sample format rejected");
    check(a.bind(binding(6)) == Reject::None, "recover sample format");

    bad = block(0, 6);
    bad.clock.domain = 8;
    d = a.submit(bad);
    check(!d.allowed && d.reason == Reject::ClockMismatch && d.state == State::Faulted, "wrong clock domain rejected");
    check(a.bind(binding(7)) == Reject::None, "recover clock domain");

    bad = block(0, 7);
    bad.clock.blockFrames = 64;
    bad.frames = 64;
    d = a.submit(bad);
    check(!d.allowed && d.reason == Reject::ClockMismatch && d.state == State::Faulted, "wrong block clock rejected");
}

void invalidRebindAndOverflow() {
    Admission a;
    Binding bad = binding();
    bad.speakerId = 0;
    check(a.bind(bad) == Reject::InvalidBinding && a.state() == State::Off, "invalid bind while off");

    check(a.bind(binding()) == Reject::None && a.submit(block(0)).allowed, "active baseline");
    check(a.bind(bad) == Reject::InvalidBinding && a.state() == State::Active && a.binding() == binding(),
          "invalid rebind preserves active binding");
    check(a.bind(binding()) == Reject::GenerationChanged && a.state() == State::Active
              && a.binding() == binding(),
          "same-generation rebind preserves active binding");
    check(a.submit(block(128)).allowed, "active stream survives rejected rebind");

    // A block whose end would overflow uint64 rejects without advancing.
    const std::uint64_t lastAligned =
        (std::numeric_limits<std::uint64_t>::max() / 128) * 128;
    Admission b;
    check(b.bind(binding()) == Reject::None, "bind overflow fixture");
    const auto beforeEdge = b.submit(block(lastAligned - 128));
    check(beforeEdge.allowed, "block ending at last aligned timestamp admitted");
    const auto overflow = b.submit(block(lastAligned));
    check(!overflow.allowed && overflow.reason == Reject::MisalignedBlock && overflow.state == State::Active,
          "timestamp overflow rejected without faulting");
}

void staleBindReplayRejectedAfterDisconnect() {
    Admission a;
    check(a.bind(binding(3)) == Reject::None, "replay fixture bind");
    check(a.submit(block(0, 3)).allowed && a.submit(block(128, 3)).allowed, "replay fixture active");
    check(a.disconnect() == Reject::Disconnected && a.state() == State::Faulted, "replay fixture disconnect");

    // Rebinding the old credential must not reset the sequence or accept replay.
    check(a.bind(binding(3)) == Reject::GenerationChanged && a.state() == State::Faulted,
          "old credential rebind rejected");
    const auto replay = a.submit(block(0, 3));
    check(!replay.allowed && replay.reason == Reject::Faulted && replay.state == State::Faulted,
          "replayed old timestamp rejected");

    // A new explicit generation authorizes a fresh epoch.
    check(a.bind(binding(4)) == Reject::None && a.state() == State::Bound, "new generation authorized");
    check(a.submit(block(0, 4)).allowed, "new generation epoch admitted");
    check(a.submit(block(0, 3)).reason == Reject::GenerationChanged && a.state() == State::Faulted,
          "old generation replay rejected after new authorization");
    check(a.bind(binding(5)) == Reject::None && a.submit(block(0, 5)).allowed,
          "next explicit generation resumes admission");
}
} // namespace

int main() {
    defaultsOffAndBindValidation();
    sameGenerationAlignedSequence();
    linkAndIdentityFaults();
    formatAndClockFaults();
    invalidRebindAndOverflow();
    staleBindReplayRejectedAfterDisconnect();
    std::cout << "echo_reference_admission_tests: ok\n";
    return 0;
}
