// SPDX-License-Identifier: AGPL-3.0-only
#include "effects.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace fw::fx {
namespace {
float level(double db) noexcept {
    return db == -60 ? 0.0f : static_cast<float>(std::pow(10.0, db / 20));
}

// Protect subsequent processors against pathological cascades of boosts.
// The final bus limiter, not this internal guard, sets the output ceiling.
float bounded(float x) noexcept {
    return std::isfinite(x) ? std::clamp(x, -65536.f, 65536.f) : 0.f;
}
} // namespace

bool Draft::append(std::wstring_view name, double a, double b, std::span<const double> p) noexcept {
    const auto source = [&](double i) { return i >= 0 && i <= count && std::floor(i) == i; };
    if (count == maxLength || !source(a) || !source(b) || (name != L"mix" && b != 0)) return false;
    const auto one = [&](double min, double max) { return p.size() == 1 && p[0] >= min && p[0] <= max; };
    Node n;
    n.a = static_cast<std::uint8_t>(a);
    n.b = static_cast<std::uint8_t>(b);
    if (name == L"silence" && a == 0 && p.empty()) n.kind = Kind::silence;
    else if (name == L"mono" && p.empty()) n.kind = Kind::mono;
    else if (name == L"swap" && p.empty()) n.kind = Kind::swap;
    else if (name == L"invert" && p.empty()) n.kind = Kind::invert;
    else if (name == L"gain" && one(-60, 12)) {
        n.kind = Kind::gain;
        n.x = level(p[0]);
    } else if (name == L"pan" && one(-100, 100)) {
        n.kind = Kind::pan;
        n.x = static_cast<float>(1 - std::max(0., p[0]) / 100);
        n.y = static_cast<float>(1 + std::min(0., p[0]) / 100);
    } else if (name == L"width" && one(0, 200)) {
        n.kind = Kind::width;
        n.x = static_cast<float>(p[0] / 100);
    } else if (name == L"mix" && p.size() == 2 && p[0] >= -60 && p[0] <= 12 && p[1] >= -60 && p[1] <= 12) {
        n.kind = Kind::mix;
        n.x = level(p[0]);
        n.y = level(p[1]);
    } else if ((name == L"highpass" && one(20, 1000)) || (name == L"lowpass" && one(1000, 20000))) {
        const bool high = name == L"highpass";
        n.kind = high ? Kind::highpass : Kind::lowpass;
        // Bilinear one-pole filter with a prewarped -3 dB corner.
        const double k = std::tan(std::numbers::pi * p[0] / rate);
        n.x = static_cast<float>((high ? 1 : k) / (1 + k));
        n.y = static_cast<float>((1 - k) / (1 + k));
    } else if (name == L"softclip" && one(0, 24)) {
        n.kind = Kind::softclip;
        n.x = level(p[0]);
    } else return false;
    nodes[count++] = n;
    return true;
}

bool Plan::attach(unsigned input, unsigned output, const Draft& draft) noexcept {
    if (input > bus || output >= maxOutputs || !draft.count || racks == maxRacks ||
        used + draft.count > maxNodes || ranges[input][output].count) return false;
    // Reject dead nodes too. The last instruction is the only sink.
    unsigned live = 1u << draft.count;
    for (unsigned i = draft.count; i; --i) {
        if (!(live & (1u << i))) return false;
        const auto& n = draft.nodes[i - 1];
        live |= (1u << n.a) | (1u << n.b);
    }
    ranges[input][output] = {static_cast<std::uint8_t>(used), static_cast<std::uint8_t>(draft.count)};
    for (unsigned i = 0; i < draft.count; ++i) {
        nodes[used] = draft.nodes[i];
        nodes[used].slot = static_cast<std::uint8_t>(used);
        ++used;
    }
    ++racks;
    return true;
}

bool rewired(Rack before, Rack after) noexcept {
    if (before.size() != after.size()) return true;
    for (std::size_t i = 0; i < before.size(); ++i) {
        const auto& a = before[i];
        const auto& b = after[i];
        if (a.kind != b.kind || a.a != b.a || a.b != b.b) return true;
        // Muting a parallel branch must also flush downstream shared effects.
        if ((a.kind == Kind::gain || a.kind == Kind::mix) && (a.x == 0) != (b.x == 0)) return true;
        if (a.kind == Kind::mix && (a.y == 0) != (b.y == 0)) return true;
    }
    return false;
}

void Engine::clear(Rack rack) noexcept {
    for (const auto& n : rack) memory[n.slot] = {};
}

void Engine::process(Rack rack, std::span<Frame> frames) noexcept {
    std::array<Frame, maxLength + 1> values;
    for (auto& sample : frames) {
        values[0] = sample;
        unsigned count = 0;
        for (const auto& n : rack) {
            Frame s = values[n.a];
            switch (n.kind) {
            case Kind::silence: s = {}; break;
            case Kind::gain: s = {s.l * n.x, s.r * n.x}; break;
            case Kind::pan: s = {s.l * n.x, s.r * n.y}; break;
            case Kind::width: {
                const float mid = (s.l + s.r) * 0.5f, side = (s.l - s.r) * 0.5f * n.x;
                s = {mid + side, mid - side};
                break;
            }
            case Kind::mono: s.fold(); break;
            case Kind::swap: std::swap(s.l, s.r); break;
            case Kind::invert: s = {-s.l, -s.r}; break;
            case Kind::mix: {
                const Frame t = values[n.b];
                s = {s.l * n.x + t.l * n.y, s.r * n.x + t.r * n.y};
                break;
            }
            case Kind::highpass:
            case Kind::lowpass: {
                auto& state = memory[n.slot];
                const Frame x{s.l * n.x, s.r * n.x};
                s = {x.l + state.l, x.r + state.r};
                const float sign = n.kind == Kind::highpass ? -1.f : 1.f;
                state = {sign * x.l + s.l * n.y, sign * x.r + s.r * n.y};
                break;
            }
            case Kind::softclip: s = {std::tanh(s.l * n.x), std::tanh(s.r * n.x)}; break;
            }
            values[++count] = {bounded(s.l), bounded(s.r)};
        }
        sample = values[count];
    }
}
} // namespace fw::fx
