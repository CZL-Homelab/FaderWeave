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
Binding binding() { return Binding{11, 3, format(), clock()}; }
Block block(std::uint64_t timestamp) {
    return Block{true, 11, 3, format(), clock(), timestamp, 128};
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

    // A fresh explicit bind restarts sequence tracking while staying on.
    check(a.bind(binding()) == Reject::None && a.state() == State::Bound, "rebind");
    check(a.submit(block(4096)).allowed, "rebind accepts new aligned start");
    a.disable();
    check(!a.submit(block(4224)).allowed && a.state() == State::Off, "disabled rejects");
}

void linkAndIdentityFaults() {
    Admission a;
    check(a.bind(binding()) == Reject::None && a.submit(block(0)).allowed, "baseline");

    // Loss of link from the block flag.
    Block lost = block(128);
    lost.connected = false;
    const auto d = a.submit(lost);
    check(!d.allowed && d.reason == Reject::Disconnected && d.state == State::Faulted, "disconnect rejected");
    const auto blocked = a.submit(block(128));
    check(!blocked.allowed && blocked.reason == Reject::Faulted && blocked.state == State::Faulted, "fault latches");
    check(a.bind(binding()) == Reject::None && a.submit(block(128)).allowed, "rebind recovers after disconnect");

    // Explicit disconnect notification faults an active stream.
    check(a.disconnect() == Reject::Disconnected && a.state() == State::Faulted, "explicit disconnect faults");
    check(a.submit(block(256)).reason == Reject::Faulted, "faulted rejects valid block");

    // Device switch rejects and latches; explicit rebind binds the new device.
    check(a.bind(binding()) == Reject::None, "rebind before switch");
    Block switched = block(0);
    switched.speakerId = 12;
    const auto ds = a.submit(switched);
    check(!ds.allowed && ds.reason == Reject::DeviceChanged && ds.state == State::Faulted, "device switch rejected");
    check(a.submit(block(0)).reason == Reject::Faulted, "old device blocked after switch fault");
    Binding other = binding();
    other.speakerId = 12;
    check(a.bind(other) == Reject::None && a.submit(block(0)).reason == Reject::DeviceChanged,
          "old speaker block no longer accepted after rebind");
    check(a.bind(other) == Reject::None, "rebind after old-device fault");
    Block newDevice = block(0);
    newDevice.speakerId = 12;
    check(a.submit(newDevice).allowed, "explicit rebind adopts new device");

    // A different generation (older or newer) is never admitted.
    check(a.bind(binding()) == Reject::None, "rebind generation baseline");
    Block older = block(0);
    older.generation = 2;
    const auto dgOld = a.submit(older);
    check(!dgOld.allowed && dgOld.reason == Reject::GenerationChanged && dgOld.state == State::Faulted,
          "older generation rejected");
    check(a.bind(binding()) == Reject::None, "rebind after old generation fault");
    Block newer = block(0);
    newer.generation = 4;
    const auto dgNew = a.submit(newer);
    check(!dgNew.allowed && dgNew.reason == Reject::GenerationChanged && dgNew.state == State::Faulted,
          "newer generation rejected");
}

void formatAndClockFaults() {
    Admission a;
    check(a.bind(binding()) == Reject::None, "bind");

    Block bad = block(0);
    bad.format.channels = 1;
    auto d = a.submit(bad);
    check(!d.allowed && d.reason == Reject::FormatMismatch && d.state == State::Faulted, "wrong channels rejected");
    check(a.bind(binding()) == Reject::None, "recover format");

    bad = block(0);
    bad.format.sampleRate = 44100;
    d = a.submit(bad);
    check(!d.allowed && d.reason == Reject::FormatMismatch && d.state == State::Faulted, "wrong rate rejected");
    check(a.bind(binding()) == Reject::None, "recover rate");

    bad = block(0);
    bad.format.sample = SampleFormat::Int16;
    d = a.submit(bad);
    check(!d.allowed && d.reason == Reject::FormatMismatch && d.state == State::Faulted, "wrong sample format rejected");
    check(a.bind(binding()) == Reject::None, "recover sample format");

    bad = block(0);
    bad.clock.domain = 8;
    d = a.submit(bad);
    check(!d.allowed && d.reason == Reject::ClockMismatch && d.state == State::Faulted, "wrong clock domain rejected");
    check(a.bind(binding()) == Reject::None, "recover clock domain");

    bad = block(0);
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
    check(a.submit(block(128)).allowed, "active stream survives invalid rebind");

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
} // namespace

int main() {
    defaultsOffAndBindValidation();
    sameGenerationAlignedSequence();
    linkAndIdentityFaults();
    formatAndClockFaults();
    invalidRebindAndOverflow();
    std::cout << "echo_reference_admission_tests: ok\n";
    return 0;
}
