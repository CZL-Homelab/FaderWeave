// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
//
// Echo-reference admission policy (device-free, header-only, no DSP).
//
// This is NOT an echo canceller and never touches audio samples. It is NOT
// identity authentication: generation is an opaque epoch supplied by a
// single controlling owner, not an authenticated credential. It is only a
// small fail-closed admission policy for a speaker reference block. A
// default-constructed Admission is off; a caller must explicitly bind the
// speaker reference id, generation, format and clock. Only blocks with that
// identity and contract, from the same generation, and with a contiguous
// block-aligned timestamp sequence are allowed.
//
// The owner-controlled generation has a monotonic high-water mark across the
// lifetime of an Admission (including fault and disable). A bind must use a
// strictly newer generation; same or older generations are rejected without
// changing state, so an old credential cannot rebind and replay timestamps
// after link loss.
//
// Loss of link, a device or generation switch, a format or clock mismatch
// latch the state machine to Faulted and reject until an explicit bind to a
// newer generation. Stale/out-of-order timestamps and misaligned/gapped
// blocks are rejected without advancing the expected position or tearing
// down the binding. No OS headers, allocation, strings, devices, timers,
// persistence, samples or cancellation algorithm live here.

#include <cstdint>
#include <limits>

namespace fw::echo_reference_admission {

inline constexpr std::uint32_t minSampleRate = 8000;
inline constexpr std::uint32_t maxSampleRate = 192000;
inline constexpr std::uint16_t maxChannels = 8;
inline constexpr std::uint32_t maxBlockFrames = 48000;

enum class SampleFormat : std::uint8_t { Unknown = 0, Int16 = 1, Float32 = 2 };

inline constexpr bool validSampleFormat(SampleFormat format) noexcept {
    return format == SampleFormat::Int16 || format == SampleFormat::Float32;
}

struct Format {
    std::uint32_t sampleRate = 0;
    std::uint16_t channels = 0;
    SampleFormat sample = SampleFormat::Unknown;
    bool operator==(const Format&) const = default;
};

inline constexpr bool validFormat(const Format& format) noexcept {
    return format.sampleRate >= minSampleRate && format.sampleRate <= maxSampleRate
        && format.channels >= 1 && format.channels <= maxChannels
        && validSampleFormat(format.sample);
}

struct Clock {
    std::uint32_t domain = 0;      // Opaque nonzero clock domain.
    std::uint32_t blockFrames = 0; // Frames per block and timestamp granularity.
    bool operator==(const Clock&) const = default;
};

inline constexpr bool validClock(const Clock& clock) noexcept {
    return clock.domain != 0 && clock.blockFrames != 0
        && clock.blockFrames <= maxBlockFrames;
}

struct Binding {
    std::uint32_t speakerId = 0;
    std::uint32_t generation = 0;
    Format format{};
    Clock clock{};
    bool operator==(const Binding&) const = default;
};

struct Block {
    bool connected = false; // False means the reference link was lost.
    std::uint32_t speakerId = 0;
    std::uint32_t generation = 0;
    Format format{};
    Clock clock{};
    std::uint64_t timestamp = 0; // First frame, in clock-domain frame units.
    std::uint32_t frames = 0;    // Frames carried by this block.
    bool operator==(const Block&) const = default;
};

enum class State : std::uint8_t { Off, Bound, Active, Faulted };

enum class Reject : std::uint8_t {
    None,
    Disabled,
    InvalidBinding,
    Faulted,
    Disconnected,
    DeviceChanged,
    GenerationChanged,
    FormatMismatch,
    ClockMismatch,
    MisalignedBlock,
    OldTimestamp,
};

struct Decision {
    bool allowed = false;
    Reject reason = Reject::Disabled;
    State state = State::Off;
    explicit operator bool() const noexcept { return allowed; }
};

class Admission {
public:
    State state() const noexcept { return state_; }
    const Binding& binding() const noexcept { return binding_; }
    bool hasBinding() const noexcept { return state_ != State::Off; }

    // Explicit opt-in for the single controlling owner. Invalid, same or
    // older-generation bindings leave the current state untouched, so a bad
    // or stale rebind cannot disrupt or reopen a binding. Only a strictly
    // newer generation may reset the timestamp sequence for a new epoch.
    Reject bind(const Binding& binding) noexcept {
        if (binding.speakerId == 0 || binding.generation == 0
            || !validFormat(binding.format) || !validClock(binding.clock)) {
            return Reject::InvalidBinding;
        }
        if (binding.generation <= highGeneration_) {
            return Reject::GenerationChanged;
        }
        binding_ = binding;
        highGeneration_ = binding.generation;
        expected_ = 0;
        hasExpected_ = false;
        state_ = State::Bound;
        return Reject::None;
    }

    void disable() noexcept {
        binding_ = Binding{};
        expected_ = 0;
        hasExpected_ = false;
        state_ = State::Off;
        // highGeneration_ deliberately survives disable so old credentials
        // cannot be replayed by toggling the policy off and on again.
    }

    // Explicit link-loss notification. A block with connected == false is
    // handled identically by submit().
    Reject disconnect() noexcept {
        if (state_ == State::Off) return Reject::Disabled;
        if (state_ == State::Faulted) return Reject::Faulted;
        expected_ = 0;
        hasExpected_ = false;
        state_ = State::Faulted;
        return Reject::Disconnected;
    }

    Decision submit(const Block& block) noexcept {
        if (state_ == State::Off) return reject(Reject::Disabled);
        if (state_ == State::Faulted) return reject(Reject::Faulted);
        if (!block.connected) return fault(Reject::Disconnected);
        if (block.speakerId != binding_.speakerId) return fault(Reject::DeviceChanged);
        if (block.generation != binding_.generation) return fault(Reject::GenerationChanged);
        if (!(block.format == binding_.format)) return fault(Reject::FormatMismatch);
        if (!(block.clock == binding_.clock)) return fault(Reject::ClockMismatch);
        if (block.frames != binding_.clock.blockFrames) return reject(Reject::MisalignedBlock);
        if (block.timestamp % binding_.clock.blockFrames != 0) return reject(Reject::MisalignedBlock);
        if (block.timestamp > std::numeric_limits<std::uint64_t>::max() - block.frames) {
            return reject(Reject::MisalignedBlock);
        }
        if (hasExpected_) {
            if (block.timestamp < expected_) return reject(Reject::OldTimestamp);
            if (block.timestamp > expected_) return reject(Reject::MisalignedBlock);
        }
        expected_ = block.timestamp + block.frames;
        hasExpected_ = true;
        state_ = State::Active;
        return Decision{true, Reject::None, state_};
    }

private:
    Decision reject(Reject reason) const noexcept {
        return Decision{false, reason, state_};
    }
    Decision fault(Reject reason) noexcept {
        expected_ = 0;
        hasExpected_ = false;
        state_ = State::Faulted;
        return Decision{false, reason, state_};
    }

    State state_ = State::Off;
    Binding binding_{};
    std::uint64_t expected_ = 0;
    bool hasExpected_ = false;
    std::uint32_t highGeneration_ = 0; // Monotonic owner-controlled epoch high-water mark.
};

} // namespace fw::echo_reference_admission
