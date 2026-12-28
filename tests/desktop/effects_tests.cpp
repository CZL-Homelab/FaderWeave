// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/mixer.hpp"
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <type_traits>
#include <vector>

using namespace fw;
namespace {
void check(bool pass, const char* what) {
    if (!pass) { std::cerr << what << '\n'; std::exit(1); }
}

struct Op {
    std::wstring_view name;
    double a = 0, b = 0;
    std::vector<double> params{};
};
bool append(fx::Draft& draft, const Op& op) {
    return draft.append(op.name, op.a, op.b, op.params);
}
void attach(Matrix& matrix, unsigned i, unsigned j, std::initializer_list<Op> ops) {
    fx::Draft draft;
    for (const auto& op : ops) check(append(draft, op), "valid instruction");
    check(matrix.effects.attach(i, j, draft), "valid graph");
}

void bounds() {
    fx::Draft draft;
    for (auto bad : std::initializer_list<Op>{
        {L"unknown"}, {L"mix", 0, 1, {0, 0}}, {L"mono", -1}, {L"swap", 1}, {L"invert", 0, 1},
        {L"gain", 0, 0, {-61}}, {L"gain", 0, 0, {std::numeric_limits<double>::quiet_NaN()}},
        {L"pan", 0, 0, {101}}, {L"width", 0, 0, {-1}}, {L"mix", 0, 0, {0}},
        {L"highpass", 0, 0, {19}}, {L"lowpass", 0, 0, {20001}}, {L"softclip", 0, 0, {25}}
    }) check(!append(draft, bad), "reject malformed instruction");

    fx::Plan graph;
    check(!graph.attach(0, 0, draft), "empty program");
    check(append(draft, {L"mono"}), "first node");
    check(!append(draft, {L"silence", 1}) && !append(draft, {L"mono", 0.5}), "invalid operand");
    check(!graph.attach(fx::bus + 1, 0, draft) && !graph.attach(0, maxOutputs, draft), "target indices");
    for (unsigned i = 0; i < fx::maxRacks; ++i)
        check(graph.attach(i / maxOutputs, i % maxOutputs, draft), "rack capacity");
    check(!graph.attach(fx::bus, 0, draft), "rack bound");
    graph = {};
    check(graph.attach(0, 0, draft) && !graph.attach(0, 0, draft), "duplicate target");
    check(append(draft, {L"swap"}) && !graph.attach(0, 1, draft), "dead node");
    graph = {};
    draft = {};
    for (unsigned i = 0; i < fx::maxLength; ++i)
        check(append(draft, {L"invert", static_cast<double>(i)}), "program length");
    check(!append(draft, {L"swap"}), "program bound");
    for (unsigned i = 0; i < fx::maxNodes / fx::maxLength; ++i)
        check(graph.attach(i, 0, draft), "total capacity");
    check(!graph.attach(fx::bus, 0, draft), "total bound");
}

bool near(Frame a, Frame b) {
    return std::abs(a.l - b.l) < 0.00001f && std::abs(a.r - b.r) < 0.00001f;
}
using Block = std::array<Frame, period>;
void processors() {
    auto engine = std::make_unique<fx::Engine>();
    const auto run = [&](std::initializer_list<Op> ops, Frame expected) {
        Matrix matrix;
        attach(matrix, 0, 0, ops);
        Frame value{0.4f, -0.2f};
        engine->process(matrix.effects.rack(0, 0), {&value, 1});
        check(near(value, expected), "sample output");
    };
    run({{L"mono"}}, {0.1f, 0.1f});
    run({{L"gain", 0, 0, {-20}}}, {0.04f, -0.02f});
    run({{L"pan", 0, 0, {-50}}}, {0.4f, -0.1f});
    run({{L"width", 0, 0, {200}}}, {0.7f, -0.5f});
    run({{L"softclip", 0, 0, {20}}}, {std::tanh(4.f), -std::tanh(2.f)});
    run({{L"silence"}, {L"mix", 1, 0, {0, -60}}}, {});
    run({{L"swap"}, {L"invert"}, {L"mix", 1, 2, {-20, 0}}}, {-0.42f, 0.24f});
    run({{L"invert"}, {L"mix", 0, 1, {0, 0}}}, {});
    for (const auto name : {L"highpass", L"lowpass"}) {
        Matrix matrix;
        attach(matrix, 0, 0, {{name, 0, 0, {1000}}});
        const auto rack = matrix.effects.rack(0, 0);
        engine->clear(rack);
        Block wave;
        for (int k = 0; k < 2; ++k) {
            for (unsigned i = 0; i < period; ++i)
                wave[i] = {static_cast<float>(std::sin(i * 2000 * std::numbers::pi / rate)), 0};
            engine->process(rack, wave);
        }
        double power = 0;
        for (auto s : wave) {
            power += s.l * s.l;
            check(s.r == 0, "filter stereo isolation");
        }
        check(std::abs(power / period - 0.25) < 0.0001, "filter corner at -3 dB");
    }
}

void routing() {
    auto mixer = std::make_unique<Mixer>();
    Matrix plan;
    plan.inputs = plan.outputs = 2;
    plan.sends[0][0] = plan.sends[0][1] = plan.sends[1][0] = {1, 1};
    plan.modes[0] = BusMode::swap;
    attach(plan, 0, 0, {{L"invert"}});
    attach(plan, fx::bus, 0, {{L"pan", 0, 0, {100}}});
    mixer->apply(plan);
    Block signal, a, b;
    const auto tick = [&] {
        signal.fill({0.35f, 0.15f});
        mixer->capture(0, signal);
        signal.fill({0.2f, 0.3f});
        mixer->capture(1, signal);
        mixer->render(0, a);
        mixer->render(1, b);
    };
    for (int i = 0; i < 5; ++i) tick();
    for (auto s : a) check(near(s, {0, -0.15f}), "send -> sum -> bus mode -> rack");
    for (auto s : b) check(near(s, {0.35f, 0.15f}), "other send unchanged");
    plan.sends[0][0] = {};
    mixer->apply(plan);
    tick();
    for (auto s : a) check(near(s, {0, 0.2f}), "muting one send preserves another");
    plan.effects = {};
    attach(plan, 1, 0, {{L"silence"}});
    attach(plan, fx::bus, 1, {{L"gain", 0, 0, {12}}, {L"gain", 1, 0, {12}}});
    mixer->apply(plan);
    mixer->readMeters();
    for (int i = 0; i < 5; ++i) tick();
    for (auto s : a) check(s.l == 0 && s.r == 0, "unplugged rack never passes dry signal");
    for (auto s : b) check(std::abs(s.l) <= 0.89126f && std::abs(s.r) <= 0.89126f, "bus limiter last");
    const auto levels = mixer->readMeters();
    check(levels.limited[1] && levels.outputs[1].l > 0.89f, "meter after limiter");
}

void privacy() {
    const auto plan = [](bool cut, bool onBus) {
        Matrix s;
        s.inputs = 2;
        s.outputs = 1;
        s.sends[0][0] = s.sends[1][0] = {1, 1};
        const double db = cut ? -60 : 0;
        if (!onBus) {
            attach(s, 0, 0, {{L"mix", 0, 0, {db, -60}}, {L"highpass", 1, 0, {20}}});
            attach(s, fx::bus, 0, {{L"highpass", 0, 0, {20}}});
        } else attach(s, fx::bus, 0, {{L"gain", 0, 0, {db}}, {L"highpass", 1, 0, {20}}});
        return s;
    };
    for (unsigned test = 0; test < 6; ++test) {
        auto mixer = std::make_unique<Mixer>();
        auto s = plan(false, test == 1);
        mixer->apply(s);
        Block voice, zero{}, out;
        voice.fill({0.3f, -0.2f});
        const auto tick = [&](const Block& input) {
            mixer->capture(0, input);
            mixer->capture(1, zero);
            mixer->render(0, out);
        };
        for (int i = 0; i < 3; ++i) tick(voice);
        check(std::abs(out.back().l) > 0.001f, "nonzero filter history");
        if (test < 3) {
            auto closed = plan(true, test == 1);
            if (test == 2) { closed = s; closed.sends[0][0] = {}; }
            Matrix pending = s;
            pending.replace(closed);
            pending.replace(s);
            mixer->apply(pending);
        } else if (test == 3) mixer->discontinuity(0);
        else if (test == 4) {
            for (int k = 0; k < 3; ++k) mixer->render(0, out);
            check(mixer->readMeters().resyncs > 0, "underrun detected");
        } else {
            for (int k = 0; k < 10; ++k) mixer->capture(0, zero);
        }
        for (int k = 0; k < 4; ++k) {
            tick(zero);
            for (auto sample : out) check(sample.l == 0 && sample.r == 0, "no stale FIFO, send or bus tail");
        }
        if (test == 5) check(mixer->readMeters().resyncs > 0, "overrun detected");
    }
}
} // namespace
int main() {
    static_assert(std::is_trivially_copyable_v<Matrix> && sizeof(Matrix) <= 4096);
    bounds();
    processors();
    routing();
    privacy();
    std::cout << "Bounded stereo racks, topology, sample accuracy, privacy resets and limiting passed. Matrix "
              << sizeof(Matrix) << " bytes.\n";
}
