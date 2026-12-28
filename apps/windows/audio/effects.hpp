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
inline constexpr unsigned maxRacks = 16, maxLength = 16, maxNodes = 64, maxParams = 2;

enum class Kind : std::uint8_t {
    silence, gain, pan, width, mono, swap, invert, mix, highpass, lowpass, softclip
};

// Slots refer to persistent DSP state. The two operands are local, one-based
// indices into an already evaluated prefix. Zero denotes this insert's source.
struct Node {
    Kind kind{};
    std::uint8_t a{}, b{}, slot{};
    float x{}, y{};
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
    unsigned used = 0, racks = 0;
public:
    bool attach(unsigned input, unsigned output, const Draft& draft) noexcept;
    Rack rack(unsigned input, unsigned output) const noexcept {
        const auto range = ranges[input][output];
        return {nodes.data() + range.start, range.count};
    }
};

bool rewired(Rack before, Rack after) noexcept;

class Engine {
    std::array<Frame, maxNodes> memory{};
public:
    void clear(Rack rack) noexcept;
    void process(Rack rack, std::span<Frame> frames) noexcept;
};
} // namespace fx
} // namespace fw
