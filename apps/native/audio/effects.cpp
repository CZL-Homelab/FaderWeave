// SPDX-License-Identifier: AGPL-3.0-only
#include "effects.hpp"
#include "early_reflections.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace fw::fx {
namespace {
float level(double db) noexcept { return static_cast<float>(std::pow(10.0, db / 20)); }
float trim(double db) noexcept { return db == -60 ? 0.0f : level(db); }
float coefficient(double ms) noexcept {
    return ms == 0 ? 1.f : static_cast<float>(-std::expm1(-1000. / (rate * ms)));
}
float percent(double value) noexcept { return static_cast<float>(value / 100); }
float samples(double ms) noexcept { return static_cast<float>(ms * rate / 1000); }
float peak(Frame s) noexcept { return std::max(std::abs(s.l), std::abs(s.r)); }
Frame scale(Frame s, float amount) noexcept { return {s.l * amount, s.r * amount}; }
Frame sum(Frame a, Frame b) noexcept { return {a.l + b.l, a.r + b.r}; }
Frame diff(Frame a, Frame b) noexcept { return {a.l - b.l, a.r - b.r}; }
Frame blend(Frame a, Frame b, float wet) noexcept { return sum(scale(a, 1 - wet), scale(b, wet)); }
float approach(float from, float to, float step) noexcept {
    return step == 1 ? to : from + (to - from) * step;
}
float pulse(double phase) noexcept { return static_cast<float>(std::abs(phase * 2 - 1)); }
float advance(double& phase, float step) noexcept {
    phase += step;
    if (phase >= 1) phase -= 1;
    return pulse(phase);
}
bool usesHistory(Kind kind) noexcept {
    return kind == Kind::delay || kind == Kind::chorus || kind == Kind::flanger ||
           kind == Kind::reverb || kind == Kind::dualEcho || kind == Kind::shortIR;
}
// The compiler initially packs inserts in message order. Keep addresses
// stable for unaffected racks when an earlier processor is added or removed.
struct Slots {
    static_assert(maxNodes <= 64 && maxDelays <= 32);
    std::uint64_t nodes = 0;
    unsigned histories = 0;
    void reserve(const Node& n) noexcept {
        nodes |= std::uint64_t{1} << n.slot;
        if (n.history < maxDelays) histories |= 1u << n.history;
    }
    void assign(Node& n) noexcept {
        n.slot = static_cast<std::uint8_t>(std::countr_one(nodes));
        if (usesHistory(n.kind)) n.history = static_cast<std::uint8_t>(std::countr_one(histories));
        reserve(n);
    }
};
float wetness(const Node& node) noexcept {
    if (node.kind == Kind::delay) return node.echo.wet;
    if (node.kind == Kind::dualEcho) return node.dual.wet;
    if (node.kind == Kind::shortIR) return node.irWet;
    if (node.kind == Kind::reverb) return node.room.wet;
    return node.mod.wet;
}
bool hasWetControl(Kind kind) noexcept {
    return usesHistory(kind) || kind == Kind::phaser;
}

// Two-integrator state-variable filter, with a common state update for
// peaking and shelving. No direct-form cancellation at low frequencies.
void equalizer(Node& n, double hz, double db, double q) noexcept {
    const double a = std::pow(10., db / 40);
    double g = std::tan(std::numbers::pi * hz / rate), k = std::numbers::sqrt2;
    double m0 = 1, m1 = 0, m2 = 0;
    if (n.kind == Kind::eq) {
        k = 1 / (q * a);
        m1 = k * (a * a - 1);
    } else if (n.kind == Kind::lowshelf) {
        g /= std::sqrt(a);
        m1 = k * (a - 1);
        m2 = a * a - 1;
    } else {
        g *= std::sqrt(a);
        m0 = a * a;
        m1 = k * a * (1 - a);
        m2 = 1 - a * a;
    }
    const double a1 = 1 / (1 + g * (g + k));
    n.tone = {static_cast<float>(a1), static_cast<float>(a1 * g), static_cast<float>(a1 * g * g),
              static_cast<float>(m0), static_cast<float>(m1), static_cast<float>(m2)};
}

float reduction(const Node& n, float value) noexcept {
    const auto& c = n.comp;
    if (c.slope == 0 || value <= 0) return 1;
    if (c.knee == 0) return value <= c.threshold ? 1 : std::pow(c.threshold / value, c.slope);
    const float db = 20 * std::log10(value / c.threshold);
    if (db <= -c.knee * 0.5f) return 1;
    const float d = db + c.knee * 0.5f;
    const float over = db >= c.knee * 0.5f ? db : d * d / (2 * c.knee);
    return std::pow(10.f, -over * c.slope * 0.05f);
}

// Protect subsequent processors against pathological cascades of boosts.
// The final bus limiter, not this internal guard, sets the output ceiling.
float bounded(float x) noexcept {
    if (std::abs(x) <= 65536.f) return x;
    return std::isfinite(x) ? std::clamp(x, -65536.f, 65536.f) : 0.f;
}
} // namespace

bool Draft::append(std::wstring_view name, double a, double b, std::span<const double> p) noexcept {
    const auto source = [&](double i) { return i >= 0 && i <= count && std::floor(i) == i; };
    if (count == maxLength || !source(a) || !source(b) || (name != L"mix" && b != 0)) return false;
    const auto one = [&](double min, double max) { return p.size() == 1 && p[0] >= min && p[0] <= max; };
    const auto in = [&](unsigned i, double min, double max) { return p[i] >= min && p[i] <= max; };
    Node n;
    n.a = static_cast<std::uint8_t>(a);
    n.b = static_cast<std::uint8_t>(b);
    if (name == L"silence" && a == 0 && p.empty()) n.kind = Kind::silence;
    else if (name == L"mono" && p.empty()) n.kind = Kind::mono;
    else if (name == L"swap" && p.empty()) n.kind = Kind::swap;
    else if (name == L"invert" && p.empty()) n.kind = Kind::invert;
    else if (name == L"gain" && one(-60, 12)) {
        n.kind = Kind::gain;
        n.basic.x = trim(p[0]);
    } else if (name == L"pan" && one(-100, 100)) {
        n.kind = Kind::pan;
        n.basic.x = static_cast<float>(1 - std::max(0., p[0]) / 100);
        n.basic.y = static_cast<float>(1 + std::min(0., p[0]) / 100);
    } else if (name == L"voiceColor" && p.size() == 2 && in(0, -0.5, 0.5) && in(1, 0, 1)) {
        // Store only the deltas. A neutral control passes the original sample exactly.
        n.kind = Kind::voiceColor;
        n.basic = {level(-12 * p[0]) - 1, level(12 * p[0] + 6 * p[1]) - 1};
    } else if (name == L"width" && one(0, 200)) {
        n.kind = Kind::width;
        n.basic.x = percent(p[0]);
    } else if (name == L"mix" && p.size() == 2 && p[0] >= -60 && p[0] <= 12 && p[1] >= -60 && p[1] <= 12) {
        n.kind = Kind::mix;
        n.basic = {trim(p[0]), trim(p[1])};
    } else if ((name == L"highpass" && one(20, 1000)) || (name == L"lowpass" && one(1000, 20000))) {
        const bool high = name == L"highpass";
        n.kind = high ? Kind::highpass : Kind::lowpass;
        // Bilinear one-pole filter with a prewarped -3 dB corner.
        const double k = std::tan(std::numbers::pi * p[0] / rate);
        n.basic.x = static_cast<float>((high ? 1 : k) / (1 + k));
        n.basic.y = static_cast<float>((1 - k) / (1 + k));
    } else if (name == L"softclip" && one(0, 24)) {
        n.kind = Kind::softclip;
        n.basic.x = level(p[0]);
    } else if (name == L"eq" && p.size() == 3 && in(0, 40, 16000) && in(1, -18, 18) && in(2, 0.2, 10)) {
        n.kind = Kind::eq;
        equalizer(n, p[0], p[1], p[2]);
    } else if (p.size() == 2 && in(1, -18, 18) &&
               ((name == L"lowshelf" && in(0, 40, 2000)) || (name == L"highshelf" && in(0, 1000, 16000)))) {
        n.kind = name == L"lowshelf" ? Kind::lowshelf : Kind::highshelf;
        equalizer(n, p[0], p[1], 1);
    } else if (name == L"gate" && p.size() == 5 && in(0, -80, -10) && in(1, 0, 200) &&
               in(2, 0, 1000) && in(3, 0, 2000) && in(4, -80, 0)) {
        n.kind = Kind::gate;
        n.gate = {level(p[0]), coefficient(p[1]), coefficient(p[3]), level(p[4]),
                  static_cast<unsigned>(std::lround(samples(p[2])))};
    } else if (name == L"compressor" && p.size() == 6 && in(0, -60, 0) && in(1, 1, 20) &&
               in(2, 0, 200) && in(3, 1, 2000) && in(4, 0, 18) && in(5, 0, 18)) {
        n.kind = Kind::compressor;
        n.comp = {level(p[0]), static_cast<float>(1 - 1 / p[1]), coefficient(p[2]), coefficient(p[3]),
                  level(p[4]), static_cast<float>(p[5])};
    } else if (name == L"limiter" && p.size() == 2 && in(0, -24, 0) && in(1, 1, 2000)) {
        n.kind = Kind::limiter;
        n.limit = {level(p[0]), coefficient(p[1])};
    } else if (name == L"deesser" && p.size() == 3 && in(0, 2000, 12000) && in(1, -60, 0) && in(2, 0, 24)) {
        n.kind = Kind::deesser;
        n.deess = {static_cast<float>(-std::expm1(-2 * std::numbers::pi * p[0] / rate)), level(p[1]), level(-p[2])};
    } else if (name == L"denoise" && p.size() == 2 && in(0, -80, -10) && in(1, 0, 36)) {
        n.kind = Kind::denoise;
        n.noise = {level(p[0]), level(-p[1])};
    } else if (name == L"delay" && p.size() == 3 && in(0, 1, 1000) && in(1, 0, 85) && in(2, 0, 100)) {
        n.kind = Kind::delay;
        n.echo = {samples(p[0]), percent(p[1]), percent(p[2])};
    } else if (name == L"dualEcho" && p.size() == 5 && in(0, 20, 500) && in(1, 20, 500) &&
               in(2, 0, 45) && in(3, 0, 45) && in(4, 0, 100)) {
        n.kind = Kind::dualEcho;
        n.dual = {samples(p[0]), samples(p[1]), percent(p[2]), percent(p[3]), percent(p[4])};
    } else if (name == L"shortIR" && one(0, 100)) {
        n.kind = Kind::shortIR;
        n.irWet = percent(p[0]);
    } else if (name == L"reverb" && p.size() == 3 && in(0, 0, 100) && in(1, 0, 100) && in(2, 0, 100)) {
        n.kind = Kind::reverb;
        n.room = {0.25f + 0.69f * percent(p[0]), 1 - 0.92f * percent(p[1]), percent(p[2])};
    } else if (name == L"chorus" && p.size() == 3 && in(0, 0.1, 8) && in(1, 0, 15) && in(2, 0, 100)) {
        n.kind = Kind::chorus;
        n.mod = {static_cast<float>(p[0] / rate), samples(p[1]), 0, percent(p[2])};
    } else if (name == L"flanger" && p.size() == 4 && in(0, 0.1, 5) && in(1, 0, 6) &&
               in(2, 0, 85) && in(3, 0, 100)) {
        n.kind = Kind::flanger;
        n.mod = {static_cast<float>(p[0] / rate), samples(p[1]), percent(p[2]), percent(p[3])};
    } else if (name == L"tremolo" && p.size() == 2 && in(0, 0.1, 20) && in(1, 0, 100)) {
        n.kind = Kind::tremolo;
        n.mod = {static_cast<float>(p[0] / rate), percent(p[1]), 0, 0};
    } else if (name == L"phaser" && p.size() == 3 && in(0, 0.1, 5) && in(1, 0, 100) && in(2, 0, 100)) {
        n.kind = Kind::phaser;
        n.mod = {static_cast<float>(p[0] / rate), percent(p[1]), 0, percent(p[2])};
    } else return false;
    nodes[count++] = n;
    return true;
}

bool Plan::attach(unsigned input, unsigned output, const Draft& draft) noexcept {
    if (input > bus || output >= maxOutputs || !draft.count || racks == maxRacks ||
        used + draft.count > maxNodes || ranges[input][output].count) return false;
    // Reject dead nodes too. The last instruction is the only sink.
    unsigned live = 1u << draft.count, needed = 0;
    for (unsigned i = draft.count; i; --i) {
        if (!(live & (1u << i))) return false;
        const auto& n = draft.nodes[i - 1];
        if (usesHistory(n.kind)) ++needed;
        live |= (1u << n.a) | (1u << n.b);
    }
    if (needed + histories > maxDelays) return false;
    ranges[input][output] = {static_cast<std::uint8_t>(used), static_cast<std::uint8_t>(draft.count)};
    Slots slots;
    for (unsigned i = 0; i < used; ++i) slots.reserve(nodes[i]);
    for (unsigned i = 0; i < draft.count; ++i) {
        nodes[used] = draft.nodes[i];
        slots.assign(nodes[used]);
        ++used;
    }
    histories += needed;
    ++racks;
    return true;
}

void Plan::retainSlots(const Plan& previous) noexcept {
    if (!used || !previous.used) return;
    Slots slots;
    for (unsigned i = 0; i <= bus; ++i) {
        for (unsigned j = 0; j < maxOutputs; ++j) {
            const auto range = ranges[i][j];
            if (!range.count) continue;
            const auto before = previous.rack(i, j);
            auto after = std::span(nodes).subspan(range.start, range.count);
            const bool match = before.size() == after.size() &&
                std::equal(before.begin(), before.end(), after.begin(),
                           [](const Node& a, const Node& b) { return a.kind == b.kind; });
            for (unsigned k = 0; k < range.count; ++k) {
                auto& n = after[k];
                if (!match) { n.slot = maxNodes; continue; }
                n.slot = before[k].slot;
                n.history = before[k].history;
                slots.reserve(n);
            }
        }
    }
    // Rewired inputs, mutes and wet/dry boundaries still invalidate state
    // in Mixer::apply even when the processor kinds happen to match.
    for (unsigned i = 0; i < used; ++i) if (nodes[i].slot == maxNodes) slots.assign(nodes[i]);
}

bool Plan::copySends(const Plan& source, unsigned output) noexcept {
    if (output >= maxOutputs || used) return false;
    for (unsigned i = 0; i < maxInputs; ++i) {
        const auto rack = source.rack(i,output);
        if (rack.empty()) continue;
        Draft draft;
        draft.count = static_cast<unsigned>(rack.size());
        std::copy(rack.begin(), rack.end(), draft.nodes.begin());
        if (!attach(i,output,draft)) return false;
    }
    return true;
}

bool bypassed(const Node& node) noexcept {
    if (node.kind == Kind::denoise) return node.noise.floor == 1;
    return hasWetControl(node.kind) && wetness(node) == 0;
}

bool structural(Rack before, Rack after) noexcept {
    if (before.size() != after.size()) return true;
    for (std::size_t i = 0; i < before.size(); ++i) {
        const auto& a = before[i];
        const auto& b = after[i];
        if (a.kind != b.kind || a.a != b.a || a.b != b.b || a.history != b.history) return true;
        // Muting a parallel branch must also flush downstream shared effects.
        if ((a.kind == Kind::gain || a.kind == Kind::mix) && (a.basic.x == 0) != (b.basic.x == 0)) return true;
        if (a.kind == Kind::mix && (a.basic.y == 0) != (b.basic.y == 0)) return true;
    }
    return false;
}

std::uint16_t localBypassChanges(Rack before, Rack after) noexcept {
    if (structural(before, after)) return 0;
    std::uint16_t mask = 0;
    for (std::size_t i = 0; i < before.size(); ++i)
        if (bypassed(before[i]) != bypassed(after[i])) mask |= std::uint16_t(1u << i);
    return mask;
}

bool rewired(Rack before, Rack after) noexcept {
    return structural(before, after) || localBypassChanges(before, after) != 0;
}

namespace {
bool validRack(Rack rack) noexcept {
    if (rack.size() > maxLength) return false;
    for (std::size_t i = 0; i < rack.size(); ++i) {
        const auto& n = rack[i];
        if (static_cast<unsigned>(n.kind) > static_cast<unsigned>(Kind::voiceColor) ||
            n.slot >= maxNodes || n.a > i || n.b > i) return false;
        if (usesHistory(n.kind) && n.history >= maxDelays) return false;
    }
    return true;
}
} // namespace

void Engine::clear(Rack rack) noexcept {
    for (const auto& n : rack) {
        if (n.slot < maxNodes) {
            memory[n.slot] = {};
            compressor[n.slot] = {};
        }
        if (n.history < maxDelays) histories[n.history].clear();
    }
}

Frame Engine::History::tap(unsigned ago) const noexcept {
    if (ago > valid) return {};
    constexpr unsigned size = rate + 2;
    return data[head >= ago ? head - ago : head + size - ago];
}

Frame Engine::History::interpolate(float ago) const noexcept {
    const auto whole = static_cast<unsigned>(ago);
    return blend(tap(whole), tap(whole + 1), ago - static_cast<float>(whole));
}

void Engine::History::push(Frame value) noexcept {
    data[head] = value;
    if (++head == data.size()) head = 0;
    if (valid < data.size()) ++valid;
}

Frame Engine::dualEcho(const Node::DualEcho& e, History& h, Frame s) noexcept {
    // Two independent half-second lines interleaved in one one-second slot.
    // Feedback stays on its original side. Swap only the second return.
    const auto read = [&](float delay, unsigned lane) {
        const auto whole = static_cast<unsigned>(delay);
        const auto ago = 2 * whole - lane;
        const auto a = h.tap(ago);
        const float fraction = delay - static_cast<float>(whole);
        return fraction == 0 ? a : blend(a, h.tap(ago + 2), fraction);
    };
    const auto same = read(e.same, 0);
    auto cross = read(e.cross, 1);
    h.push(sum(s, scale(same, e.sameFeedback)));
    h.push(sum(s, scale(cross, e.crossFeedback)));
    std::swap(cross.l, cross.r);
    // -9 and -15 dB. Even coherent returns at 45% feedback sum to < 0.969.
    return sum(scale(same, 0.35481339f), scale(cross, 0.17782794f));
}

Frame Engine::earlyRoom(History& h, Frame s) noexcept {
    // Every response delay exceeds a slice. Sum contiguous samples from
    // past input, without lookahead or another block of audio latency.
    constexpr unsigned slice = 128;
    static_assert(earlyFrames % slice == 0 && earlyFrames + slice <= rate + 2);
    static_assert(earlyTaps.front().delay >= slice && earlyTaps.back().delay < earlyFrames);
    auto wet = std::span(h.data).subspan<earlyFrames, slice>();
    const auto offset = h.head % slice;
    if (!offset) convolve(wet, std::span(h.data).first<earlyFrames>(), h.head, h.valid, earlyTaps);
    h.data[h.head] = s;
    if (++h.head == earlyFrames) h.head = 0;
    if (h.valid < earlyFrames) ++h.valid;
    return wet[offset];
}

Frame Engine::denoise(const Node& n, State& state, Frame s) noexcept {
    if (n.noise.floor == 1) {
        if (state.active) state = {};
        return s;
    }
    state.active = true;
    // Three complementary bands (300 Hz and 3 kHz). After the first nonzero
    // sample, learn the quietest of ten 50 ms windows per band. Keep only
    // linked stereo peak statistics, bounded by the user's threshold.
    constexpr unsigned window = rate / 20, training = window * 10;
    auto& low = state.filters[0];
    auto& lowMid = state.filters[1];
    low = blend(low, s, 0.038509f);
    lowMid = blend(lowMid, s, 0.324768f);
    const Frame bands[]{low, diff(lowMid, low), diff(s, lowMid)};
    const bool learn = state.learned < training && (state.learned || peak(s) > 0);
    if (learn) ++state.learned;
    // The window boundary and settled-training flag are sample state, not
    // per-band parameters. Hoist them out of the three-band loop.
    const bool closeWindow = learn && state.learned % window == 0;
    const bool settled = state.learned == training;
    const float floor = n.noise.floor, ceiling = n.noise.threshold;
    const float lowest = ceiling * 0.125f, open = 1 - floor;
    Frame out{};
    for (unsigned i = 0; i < 3; ++i) {
        auto& b = state.bands[i];
        const float input = peak(bands[i]);
        if (learn) {
            b.window = std::max(b.window, input);
            if (closeWindow) {
                b.quietest = std::min(b.quietest, b.window);
                b.window = 0;
            }
        }
        b.envelope = std::max(input, b.envelope * 0.99948f);
        // Training can only lower the threshold. Above the user's ceiling
        // the weight is already saturated. Keep learning and smoothing.
        float weight = 1;
        if (b.envelope < ceiling) {
            float threshold = ceiling;
            if (settled) threshold = std::clamp(1.8f * b.quietest, lowest, ceiling);
            weight = std::clamp(2 * b.envelope / threshold - 1, 0.f, 1.f);
        }
        const float wanted = floor + open * weight;
        b.gain = approach(b.gain, wanted, wanted > b.gain ? 0.04081f : 0.00026f);
        out = sum(out, scale(bands[i], b.gain));
    }
    return out;
}

Frame Engine::reverb(const Node& n, State& state, History& h, Frame s) noexcept {
    // Four decorrelated delays in two interleaved frames per sample. A
    // normalized Hadamard feedback matrix preserves energy before damping.
    const Frame a{h.tap(2 * 1423).l, h.tap(2 * 1601).r};
    const Frame b{h.tap(2 * 1867 - 1).l, h.tap(2 * 2111 - 1).r};
    auto& p = state.filters[0];
    auto& q = state.filters[1];
    p = blend(p, a, n.room.damp);
    q = blend(q, b, n.room.damp);
    const Frame plus = sum(p, q), minus = diff(p, q);
    const float k = 0.5f * n.room.feedback;
    const Frame input = scale(s, 0.5f);
    h.push(sum(input, {(plus.l + plus.r) * k, (plus.l - plus.r) * k}));
    h.push(sum(input, {(minus.l + minus.r) * k, (minus.l - minus.r) * k}));
    return blend(s, {a.l + b.r, a.r + b.l}, n.room.wet);
}

Frame Engine::modulate(const Node& n, State& state, History& h, Frame s) noexcept {
    const float left = advance(state.phase, n.mod.step);
    const float right = pulse(state.phase < 0.75 ? state.phase + 0.25 : state.phase - 0.75);
    const float base = n.kind == Kind::chorus ? 0.012f * rate : 1.f;
    const Frame wet{h.interpolate(base + left * n.mod.depth).l, h.interpolate(base + right * n.mod.depth).r};
    h.push(sum(s, scale(wet, n.mod.feedback)));
    return blend(s, wet, n.mod.wet);
}

void Engine::process(Rack rack, std::span<Frame> frames) noexcept {
    if (!validRack(rack)) {
        for (auto& sample : frames)
            sample = {bounded(sample.l), bounded(sample.r)};
        return;
    }
    std::array<Frame, maxLength + 1> values;
    for (auto& sample : frames) {
        // The mixer sanitizes captured frames, but the portable engine can be
        // called directly. Bound before the first node so one malformed or
        // extreme sample cannot poison its persistent state or leak through
        // an empty rack.
        values[0] = {bounded(sample.l), bounded(sample.r)};
        unsigned count = 0;
        for (const auto& n : rack) {
            Frame s = values[n.a];
            auto& state = memory[n.slot];
            if (hasWetControl(n.kind)) {
                if (wetness(n) == 0) {
                    // A zero-wet node is a local bypass boundary even when the
                    // portable Engine is called without Mixer::apply. Clear
                    // this node's state and history once, then leave the dry
                    // sample untouched until wet processing resumes.
                    if (state.wetActive) {
                        if (n.history < maxDelays) histories[n.history].clear();
                        state = {};
                    }
                    values[++count] = {bounded(s.l), bounded(s.r)};
                    continue;
                }
                state.wetActive = true;
            }
            switch (n.kind) {
            case Kind::silence: s = {}; break;
            case Kind::gain: s = scale(s, n.basic.x); break;
            case Kind::pan: s = {s.l * n.basic.x, s.r * n.basic.y}; break;
            case Kind::voiceColor: {
                // Independent low and high shelves from two one-pole splits at
                // 200 and 3200 Hz. The coefficients are 1-exp(-2*pi*f/48000).
                auto& low = state.filters[0];
                auto& body = state.filters[1];
                low = blend(low, s, 0.0258402f);
                body = blend(body, s, 0.3422162f);
                // The neutral center (both gains zero) passes the original
                // sample bit-for-bit, including signed zero and denormals,
                // while keeping both split filters continuous for a later
                // nonzero color edit.
                if (n.basic.x == 0 && n.basic.y == 0) break;
                s = sum(s, sum(scale(low, n.basic.x), scale(diff(s, body), n.basic.y)));
                break;
            }
            case Kind::width: {
                // 100% is the documented neutral setting. Keep the original
                // samples bit-for-bit instead of paying mid/side rounding.
                if (n.basic.x == 1) break;
                const float mid = (s.l + s.r) * 0.5f, side = (s.l - s.r) * 0.5f * n.basic.x;
                s = {mid + side, mid - side};
                break;
            }
            case Kind::mono: s.fold(); break;
            case Kind::swap: std::swap(s.l, s.r); break;
            case Kind::invert: s = {-s.l, -s.r}; break;
            case Kind::mix: {
                const Frame t = values[n.b];
                // A zeroed branch cannot contribute even a signed zero.
                // Pass the sole nonzero branch through bit-for-bit instead.
                if (n.basic.y == 0 && n.basic.x == 1) break;
                if (n.basic.x == 0 && n.basic.y == 1) { s = t; break; }
                s = sum(scale(s, n.basic.x), scale(t, n.basic.y));
                break;
            }
            case Kind::highpass:
            case Kind::lowpass: {
                auto& z = state.filters[0];
                const Frame x = scale(s, n.basic.x);
                s = sum(x, z);
                const float sign = n.kind == Kind::highpass ? -1.f : 1.f;
                z = sum(scale(x, sign), scale(s, n.basic.y));
                break;
            }
            case Kind::softclip: s = {std::tanh(s.l * n.basic.x), std::tanh(s.r * n.basic.x)}; break;
            case Kind::eq:
            case Kind::lowshelf:
            case Kind::highshelf: {
                auto& z1 = state.filters[0];
                auto& z2 = state.filters[1];
                const auto& f = n.tone;
                const Frame v3 = diff(s, z2);
                const Frame v1 = sum(scale(z1, f.a1), scale(v3, f.a2));
                const Frame v2 = sum(z2, sum(scale(z1, f.a2), scale(v3, f.a3)));
                z1 = diff(scale(v1, 2), z1);
                z2 = diff(scale(v2, 2), z2);
                s = sum(scale(s, f.m0), sum(scale(v1, f.m1), scale(v2, f.m2)));
                break;
            }
            case Kind::gate: {
                const bool loud = peak(s) > n.gate.threshold;
                if (!loud && state.hold > n.gate.hold) state.hold = n.gate.hold;
                const bool pass = loud || state.hold;
                if (loud) state.hold = n.gate.hold;
                else if (state.hold) --state.hold;
                // A fresh slot always starts at one, regardless of the
                // previous occupant. For gates this is the closed fraction.
                state.gain = approach(state.gain, pass ? 0.f : 1.f, pass ? n.gate.attack : n.gate.release);
                s = scale(s, (1 - state.gain) + state.gain * n.gate.floor);
                break;
            }
            case Kind::compressor: {
                const float gain = reduction(n, peak(s));
                state.gain = approach(state.gain, gain, gain < state.gain ? n.comp.attack : n.comp.release);
                if (n.slot < maxNodes) compressor[n.slot] = {state.gain, true};
                s = scale(s, state.gain * n.comp.makeup);
                break;
            }
            case Kind::limiter: {
                const float amplitude = peak(s);
                const float gain = amplitude > n.limit.ceiling ? n.limit.ceiling / amplitude : 1;
                state.gain = std::min(gain, approach(state.gain, 1, n.limit.release));
                s = scale(s, state.gain);
                break;
            }
            case Kind::deesser: {
                auto& low = state.filters[0];
                low = blend(low, s, n.deess.filter);
                const Frame high = diff(s, low);
                const float amplitude = peak(high);
                const float gain = amplitude > n.deess.threshold ?
                    std::max(n.deess.floor, n.deess.threshold / amplitude) : 1;
                state.gain = approach(state.gain, gain, gain < state.gain ? 0.04081f : 0.00026f);
                s = sum(low, scale(high, state.gain));
                break;
            }
            case Kind::denoise: s = denoise(n, state, s); break;
            case Kind::delay: {
                auto& h = histories[n.history];
                const Frame echo = h.interpolate(n.echo.samples);
                h.push(sum(s, scale(echo, n.echo.feedback)));
                s = blend(s, echo, n.echo.wet);
                break;
            }
            case Kind::dualEcho:
                s = blend(s, dualEcho(n.dual, histories[n.history], s), n.dual.wet);
                break;
            case Kind::shortIR:
                s = blend(s, earlyRoom(histories[n.history], s), n.irWet);
                break;
            case Kind::reverb: s = reverb(n, state, histories[n.history], s); break;
            case Kind::chorus:
            case Kind::flanger: s = modulate(n, state, histories[n.history], s); break;
            case Kind::tremolo:
                s = scale(s, 1 - advance(state.phase, n.mod.step) * n.mod.depth);
                break;
            case Kind::phaser: {
                const float a = 0.97f - 0.48f * n.mod.depth * advance(state.phase, n.mod.step);
                Frame wet = s;
                for (auto& z : state.filters) {
                    const Frame out = diff(z, scale(wet, a));
                    z = sum(wet, scale(out, a));
                    wet = out;
                }
                s = blend(s, wet, n.mod.wet);
                break;
            }
            }
            values[++count] = {bounded(s.l), bounded(s.r)};
        }
        sample = values[count];
    }
}
} // namespace fw::fx
