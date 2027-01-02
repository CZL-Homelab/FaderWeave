// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace fw {
inline constexpr unsigned rate = 48000;
inline constexpr unsigned maxInputs = 8, maxOutputs = 8;

struct Frame {
    float l = 0, r = 0;
    void add(Frame s, Frame gain) noexcept {
        l += s.l * gain.l;
        r += s.r * gain.r;
    }
    void fold() noexcept { l = r = (l + r) * 0.5f; }
};
static_assert(sizeof(Frame) == sizeof(float) * 2);

namespace fx {
inline constexpr unsigned bus = maxInputs;
inline constexpr unsigned maxRacks = 16, maxLength = 16, maxNodes = 64, maxParams = 6, maxDelays = 8;

enum class Kind : std::uint8_t {
    silence, gain, pan, width, mono, swap, invert, mix, highpass, lowpass, softclip,
    eq, lowshelf, highshelf, gate, compressor, limiter, deesser, denoise,
    delay, reverb, chorus, flanger, tremolo, phaser, dualEcho, shortIR, voiceColor
};

// Slots refer to persistent DSP state. The two operands are local, one-based
// indices into an already evaluated prefix. Zero denotes this insert's source.
struct Node {
    struct Basic { float x, y; };
    struct Tone { float a1, a2, a3, m0, m1, m2; };
    struct Gate { float threshold, attack, release, floor; unsigned hold; };
    struct Comp { float threshold, slope, attack, release, makeup, knee; };
    struct Limit { float ceiling, release; };
    struct Deess { float filter, threshold, floor; };
    struct Noise { float threshold, floor; };
    struct Mod { float step, depth, feedback, wet; };
    struct Echo { float samples, feedback, wet; };
    struct DualEcho { float same, cross, sameFeedback, crossFeedback, wet; };
    struct Room { float feedback, damp, wet; };
    Kind kind{};
    std::uint8_t a{}, b{}, slot{}, history = maxDelays;
    union {
        Basic basic{};
        Tone tone;
        Gate gate;
        Comp comp;
        Limit limit;
        Deess deess;
        Noise noise;
        Mod mod;
        Echo echo;
        DualEcho dual;
        float irWet;
        Room room;
    };
};
using Rack = std::span<const Node>;

// Only the control thread builds programs. No strings, raw parameters or
// dynamic storage cross into the mixer.
class Draft {
    friend class Plan;
    std::array<Node, maxLength> nodes{};
    unsigned count = 0;
public:
    bool append(std::wstring_view name, double a, double b, std::span<const double> params) noexcept;
};

class Plan {
    struct Range { std::uint8_t start{}, count{}; };
    std::array<std::array<Range, maxOutputs>, maxInputs + 1> ranges{};
    std::array<Node, maxNodes> nodes{};
    unsigned used = 0, racks = 0, histories = 0;
public:
    bool attach(unsigned input, unsigned output, const Draft& draft) noexcept;
    // Called when coalescing local control edits, never per audio block.
    void retainSlots(const Plan& previous) noexcept;
    // Rebuild a single output's send inserts into an empty, independent plan.
    bool copySends(const Plan& source, unsigned output) noexcept;
    Rack rack(unsigned input, unsigned output) const noexcept {
        const auto range = ranges[input][output];
        return {nodes.data() + range.start, range.count};
    }
};

// True when the node currently selects its documented dry/bypass path.
bool bypassed(const Node& node) noexcept;
// True when rack topology, wiring, history ownership or branch muting changed.
// Local per-node dry/bypass boundaries are reported separately.
bool structural(Rack before, Rack after) noexcept;
// Bit for each node whose local dry/bypass state changed. Zero for structural
// changes or when the local boundary is unchanged.
std::uint16_t localBypassChanges(Rack before, Rack after) noexcept;
// Any structural change or local dry/bypass boundary transition.
bool rewired(Rack before, Rack after) noexcept;

// Read-only gain reduction for one DSP slot. `live` marks a compressor
// that has processed audio since the last clear; `gain` is the linear
// factor actually applied (1 = no reduction). Never derived from input or
// output peaks.
struct CompressorReading { float gain = 1; bool live = false; };

class Engine {
    struct Band {
        float window = 0, quietest = 1, gain = 1, envelope = 0;
    };
    struct State {
        std::array<Frame, 4> filters{};
        std::array<Band, 3> bands{};
        double phase = 0;
        float gain = 1;
        unsigned hold = 0, learned = 0;
        bool active = false; // Denoise has processed audio since clear or bypass.
        bool wetActive = false; // Wet effect processed since clear or zero-wet bypass.
    };
    // All long histories are allocated with the mixer before streaming.
    // A reset invalidates every sample in O(1), including wrapped readers.
    struct History {
        std::array<Frame, rate + 2> data{};
        unsigned head = 0, valid = 0;
        void clear() noexcept { head = valid = 0; }
        Frame tap(unsigned ago) const noexcept;
        Frame interpolate(float ago) const noexcept;
        void push(Frame value) noexcept;
    };
    std::array<History, maxDelays> histories{};
    std::array<State, maxNodes> memory{};
    // Read-only gain reduction by stable DSP slot (see CompressorReading).
    std::array<CompressorReading, maxNodes> compressor{};
    static Frame denoise(const Node& node, State& state, Frame s) noexcept;
    static Frame dualEcho(const Node::DualEcho& echo, History& history, Frame s) noexcept;
    static Frame earlyRoom(History& history, Frame s) noexcept;
    static Frame reverb(const Node& node, State& state, History& history, Frame s) noexcept;
    static Frame modulate(const Node& node, State& state, History& history, Frame s) noexcept;
public:
    void clear(Rack rack) noexcept;
    void process(Rack rack, std::span<Frame> frames) noexcept;
    CompressorReading compressorReading(unsigned slot) const noexcept {
        return slot < maxNodes ? compressor[slot] : CompressorReading{};
    }
};
} // namespace fx
} // namespace fw
