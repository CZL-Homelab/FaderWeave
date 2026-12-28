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
    for (const auto& bad : std::initializer_list<Op>{
        {L"eq", 0, 0, {40, 0, 0}}, {L"lowshelf", 0, 0, {2001, 0}}, {L"highshelf", 0, 0, {1000, 19}},
        {L"gate", 0, 0, {-40, 0, 1001, 0, -60}}, {L"compressor", 0, 0, {-30, 3, 0, 100, 0, 19}},
        {L"limiter", 0, 0, {1, 50}}, {L"deesser", 0, 0, {1000, 0, 10}}, {L"denoise", 0, 0, {-20, 37}},
        {L"delay", 0, 0, {1000, 86, 10}}, {L"reverb", 0, 0, {60, -1, 60}}, {L"chorus", 0, 0, {8, 16, 0}},
        {L"flanger", 0, 0, {5, 6, 100, 100}}, {L"tremolo", 0, 0, {0, 100}}, {L"phaser", 0, 0, {5, 50, 101}}
    }) check(!append(draft, bad), "reject out-of-range effects");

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
    graph = {};
    draft = {};
    check(append(draft, {L"delay", 0, 0, {1000, 85, 100}}) &&
          append(draft, {L"reverb", 1, 0, {100, 0, 100}}) &&
          append(draft, {L"chorus", 2, 0, {8, 15, 100}}) &&
          append(draft, {L"flanger", 3, 0, {5, 6, 85, 100}}), "history family");
    check(graph.attach(0, 0, draft) && graph.attach(1, 0, draft), "eight histories");
    check(!graph.attach(fx::bus, 0, draft), "history limit");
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
            power += static_cast<double>(s.l) * s.l;
            check(s.r == 0, "filter stereo isolation");
        }
        check(std::abs(power / period - 0.25) < 0.0001, "filter corner at -3 dB");
    }
}

void dynamics() {
    auto engine = std::make_unique<fx::Engine>();
    Matrix matrix;
    fx::Rack rack;
    const auto setup = [&](const Op& op) {
        matrix = {};
        attach(matrix, 0, 0, {op});
        rack = matrix.effects.rack(0, 0);
        engine->clear(rack);
    };
    const auto sample = [&](Frame value) {
        engine->process(rack, {&value, 1});
        return value;
    };
    setup({L"gate", 0, 0, {-20, 0, 1, 0, -20}});
    check(near(sample({0.3f, 0.02f}), {0.3f, 0.02f}), "stereo-linked gate");
    for (int i = 0; i < 48; ++i) check(near(sample({0.02f, 0}), {0.02f, 0}), "gate hold");
    check(near(sample({0.02f, 0}), {0.002f, 0}), "gate floor");
    setup({L"compressor", 0, 0, {-20, 2, 0, 100, 0, 0}});
    check(near(sample({0.4f, -0.2f}), {0.2f, -0.1f}), "hard knee 2:1");
    setup({L"compressor", 0, 0, {-20, 2, 0, 100, 0, 8}});
    check(near(sample({0.1f, 0}), {0.1f * std::pow(10.f, -0.5f / 20), 0}), "soft knee midpoint");
    setup({L"limiter", 0, 0, {-20, 100}});
    check(near(sample({1, -0.4f}), {0.1f, -0.04f}), "linked limiter");
    setup({L"deesser", 0, 0, {4000, -40, 20}});
    for (unsigned n = 0; n < period; ++n)
        sample({n % 2 ? 0.3f : -0.3f, 0.1f});
    auto value = sample({-0.3f, 0.1f});
    check(std::abs(value.l) < 0.12f && std::abs(value.r - 0.1f) < 0.0001f, "de-ess highs only");
    setup({L"denoise", 0, 0, {-40, 20}});
    Block block;
    const auto drive = [&](float level, unsigned packets) {
        for (unsigned i = 0; i < packets; ++i) {
            block.fill({level, 0});
            engine->process(rack, block);
        }
        return block.back().l;
    };
    drive(0, 60);
    check(drive(0.001f, 49) < 0.00015f, "suppression below threshold");
    check(drive(0.003f, 4) > 0.0029f, "learned floor after 500 ms of signal");
    engine->clear(rack);
    check(drive(0.003f, 40) < 0.0004f, "clear learned floor");
    setup({L"tremolo", 0, 0, {10, 100}});
    check(sample({1, 1}).l < 0.001f && drive(1, 5) > 0.999f, "tremolo half cycle");
    setup({L"phaser", 0, 0, {5, 100, 50}});
    value = sample({1, 0});
    check(value.l > 0.5f && value.l < 0.7f && value.r == 0, "all-pass mix");
    for (const auto& op : std::initializer_list<Op>{{L"eq", 0, 0, {1000, 6, 2}},
            {L"lowshelf", 0, 0, {1000, 12}}, {L"highshelf", 0, 0, {1000, 12}}}) {
        setup(op);
        for (int k = 0; k < 5; ++k) {
            for (unsigned i = 0; i < period; ++i)
                block[i] = {static_cast<float>(std::sin(i * 2000 * std::numbers::pi / rate)), 0};
            engine->process(rack, block);
        }
        double power = 0;
        for (auto s : block) power += static_cast<double>(s.l) * s.l;
        check(std::abs(10 * std::log10(2 * power / period) - 6) < 0.01, "EQ +6 dB at center");
    }
}

void histories() {
    auto engine = std::make_unique<fx::Engine>();
    for (const auto& op : std::initializer_list<Op>{
        {L"delay", 0, 0, {1000, 50, 100}}, {L"reverb", 0, 0, {100, 0, 100}},
        {L"chorus", 0, 0, {8, 15, 100}}, {L"flanger", 0, 0, {5, 6, 85, 100}}
    }) {
        Matrix matrix;
        attach(matrix, 0, 0, {op});
        const auto rack = matrix.effects.rack(0, 0);
        engine->clear(rack);
        std::vector<Frame> audio(2 * rate + 1);
        audio[0] = {0.5f, -0.25f};
        engine->process(rack, audio);
        check(near(audio[0], {}), "fully wet path has no dry impulse");
        check(std::any_of(audio.begin(), audio.end(), [](auto s) { return std::abs(s.l) > 0.001f; }), "wet impulse");
        for (auto s : audio) check(std::abs(s.l) < 2 && std::abs(s.r) < 2, "bounded feedback");
        if (op.name == L"delay") {
            check(near(audio[rate], {0.5f, -0.25f}), "one second stereo delay");
            check(near(audio[2 * rate], {0.25f, -0.125f}), "feedback after wrap");
        }
        std::fill(audio.begin(), audio.end(), Frame{0.2f, -0.3f});
        engine->process(rack, audio);
        engine->clear(rack);
        std::fill(audio.begin(), audio.end(), Frame{});
        engine->process(rack, audio);
        for (auto s : audio) check(s.l == 0 && s.r == 0, "cleared even after ring wrap");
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
            attach(s, 0, 0, {{L"mix", 0, 0, {db, -60}}, {L"highpass", 1, 0, {20}}, {L"delay", 2, 0, {20, 70, 30}}});
            attach(s, fx::bus, 0, {{L"highpass", 0, 0, {20}}, {L"reverb", 1, 0, {70, 20, 30}}});
        } else attach(s, fx::bus, 0, {{L"gain", 0, 0, {db}}, {L"highpass", 1, 0, {20}}, {L"delay", 2, 0, {15, 60, 50}}});
        return s;
    };
    for (unsigned test = 0; test < 6; ++test) {
        auto mixer = std::make_unique<Mixer>();
        auto s = plan(false, test == 1);
        if (test < 3) s.processing[0].highPass = true;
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
            closed.processing[0].highPass = true;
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
        for (int k = 0; k < 12; ++k) {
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
    dynamics();
    histories();
    routing();
    privacy();
    std::cout << "Bounded stereo racks, topology, sample accuracy, privacy resets and limiting passed. Matrix "
              << sizeof(Matrix) << " bytes.\n";
}
