// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/mixer.hpp"
#include "audio/early_reflections.hpp"
#include <bit>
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
        {L"voiceColor", 0, 0, {-0.501, 1}}, {L"voiceColor", 0, 0, {0.501, 1}},
        {L"voiceColor", 0, 0, {0, -0.001}}, {L"voiceColor", 0, 0, {0, 1.001}},
        {L"voiceColor", 0, 0, {0}}, {L"voiceColor", 0, 1, {0.2, 0.9}},
        {L"highpass", 0, 0, {19}}, {L"lowpass", 0, 0, {20001}}, {L"softclip", 0, 0, {25}}
    }) check(!append(draft, bad), "reject malformed instruction");
    for (const auto& bad : std::initializer_list<Op>{
        {L"eq", 0, 0, {40, 0, 0}}, {L"lowshelf", 0, 0, {2001, 0}}, {L"highshelf", 0, 0, {1000, 19}},
        {L"gate", 0, 0, {-40, 0, 1001, 0, -60}}, {L"compressor", 0, 0, {-30, 3, 0, 100, 0, 19}},
        {L"limiter", 0, 0, {1, 50}}, {L"deesser", 0, 0, {1000, 0, 10}}, {L"denoise", 0, 0, {-20, 37}},
        {L"delay", 0, 0, {1000, 86, 10}}, {L"reverb", 0, 0, {60, -1, 60}}, {L"chorus", 0, 0, {8, 16, 0}},
        {L"dualEcho", 0, 0, {19, 20, 0, 0, 100}}, {L"dualEcho", 0, 0, {500, 501, 0, 0, 100}},
        {L"dualEcho", 0, 0, {20, 20, 0, 46, 0}}, {L"dualEcho", 0, 0, {20, 20, 45, 45, 101}},
        {L"shortIR", 0, 0, {101}}, {L"shortIR", 0, 0, {-1}}, {L"shortIR", 0, 0, {50, 50}},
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
    run({{L"voiceColor", 0, 0, {0, 0}}}, {0.4f, -0.2f});
    for (double tilt : {-0.5, 0., 0.5}) {
        Matrix m;
        attach(m, 0, 0, {{L"voiceColor", 0, 0, {tilt, 1}}});
        const auto rack = m.effects.rack(0, 0);
        engine->clear(rack);
        Block sample;
        sample.fill({0.25f, 0});
        engine->process(rack, sample);
        const float expected = 0.25f * static_cast<float>(std::pow(10., -12 * tilt / 20));
        check(near(sample.back(), {expected, 0}), "voice color DC gain, no crossfeed");
        if (tilt == 0) check(sample.front().l > 0.4f, "brightness boosts high frequencies");
        engine->clear(rack);
        sample.fill({});
        engine->process(rack, sample);
        for (auto frame : sample) check(near(frame, {}), "voice color reset");
    }
    run({{L"width", 0, 0, {200}}}, {0.7f, -0.5f});
    {
        Matrix identity, narrowed;
        attach(identity, 0, 0, {{L"width", 0, 0, {100}}});
        attach(narrowed, 0, 0, {{L"width", 0, 0, {60}}});
        const auto idRack = identity.effects.rack(0, 0);
        const auto narrowRack = narrowed.effects.rack(0, 0);
        const Frame edge[]{{-0.f, 1.f}, {std::numeric_limits<float>::denorm_min(), -2.5f},
                           {65536.f, -65536.f}, {-0.25f, 0.125f}};
        for (const auto in : edge) {
            Frame out = in;
            engine->process(idRack, {&out, 1});
            check(std::bit_cast<std::uint32_t>(out.l) == std::bit_cast<std::uint32_t>(in.l) &&
                  std::bit_cast<std::uint32_t>(out.r) == std::bit_cast<std::uint32_t>(in.r),
                  "100% width preserves finite samples bit-for-bit");
        }
        bool exact = true, changed = false;
        for (unsigned n = 0; n < 2 * period; ++n) {
            Frame in{std::sin(n * 0.017f) * 0.7f, std::cos(n * 0.031f) * 0.4f}, out = in, narrow = in;
            engine->process(idRack, {&out, 1});
            engine->process(narrowRack, {&narrow, 1});
            exact = exact && out.l == in.l && out.r == in.r;
            changed = changed || narrow.l != in.l || narrow.r != in.r;
        }
        check(exact, "100% width matches the source without rounding");
        check(changed, "non-neutral width still scales the side signal");
    }
    {
        Matrix passA, passB;
        attach(passA, 0, 0, {{L"invert", 0, 0, {}}, {L"mix", 1, 0, {-60, 0}}});
        attach(passB, 0, 0, {{L"invert", 0, 0, {}}, {L"mix", 1, 0, {0, -60}}});
        const auto rackA = passA.effects.rack(0, 0);
        const auto rackB = passB.effects.rack(0, 0);
        const Frame edge[]{{-0.f, 1.f}, {std::numeric_limits<float>::denorm_min(), -2.5f},
                           {65536.f, -65536.f}, {-0.25f, 0.125f}, {0.3f, -0.f}};
        for (const auto in : edge) {
            Frame a = in, b = in;
            engine->process(rackA, {&a, 1});
            engine->process(rackB, {&b, 1});
            check(std::bit_cast<std::uint32_t>(a.l) == std::bit_cast<std::uint32_t>(in.l) &&
                  std::bit_cast<std::uint32_t>(a.r) == std::bit_cast<std::uint32_t>(in.r),
                  "zero B mix passes branch A bit-for-bit");
            const Frame expected{-in.l, -in.r};
            check(std::bit_cast<std::uint32_t>(b.l) == std::bit_cast<std::uint32_t>(expected.l) &&
                  std::bit_cast<std::uint32_t>(b.r) == std::bit_cast<std::uint32_t>(expected.r),
                  "zero A mix passes branch B bit-for-bit");
        }
        run({{L"invert"}, {L"mix", 1, 0, {0, -6}}},
            {-0.4f + 0.4f * std::pow(10.f, -6.f / 20), 0.2f - 0.2f * std::pow(10.f, -6.f / 20)});
    }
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
    {
        Matrix neutral;
        attach(neutral, 0, 0, {{L"compressor", 0, 0, {-20, 1, 0, 100, 0, 0}}});
        const auto neutralRack = neutral.effects.rack(0, 0);
        engine->clear(neutralRack);
        Frame quiet{-0.f, 0.4f};
        engine->process(neutralRack, {&quiet, 1});
        check(std::bit_cast<std::uint32_t>(quiet.l) == std::bit_cast<std::uint32_t>(-0.f) &&
              quiet.r == 0.4f,
              "1:1 zero-makeup compressor passes a fresh sample bit-for-bit");
        // Keep the documented release smoothing when ratio returns to 1:1.
        Matrix hot;
        attach(hot, 0, 0, {{L"compressor", 0, 0, {-20, 2, 0, 100, 0, 0}}});
        const auto hotRack = hot.effects.rack(0, 0);
        engine->clear(hotRack);
        Frame loud{0.4f, 0};
        engine->process(hotRack, {&loud, 1});
        check(near(loud, {0.2f, 0}), "ratio 2 engages before the neutral edit");
        Frame release{0.4f, 0};
        engine->process(neutralRack, {&release, 1});
        check(release.l > 0.2f && release.l < 0.21f,
              "ratio 1:1 keeps historical gain release rather than jumping");
    }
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
        {L"dualEcho", 0, 0, {20, 500, 45, 45, 100}}, {L"shortIR", 0, 0, {100}},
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

void spatialInserts() {
    auto engine = std::make_unique<fx::Engine>();
    Matrix m;
    attach(m, 0, 0, {{L"dualEcho", 0, 0, {500, 20, 30, 45, 100}}});
    attach(m, 1, 0, {{L"shortIR", 0, 0, {100}}});
    attach(m, 2, 0, {{L"dualEcho", 0, 0, {20.03125, 500, 0, 0, 50}}});
    const auto same = std::pow(10.f, -9.f / 20), cross = std::pow(10.f, -15.f / 20);
    std::vector<Frame> audio(rate + 1);
    audio[0].l = 1;
    engine->process(m.effects.rack(0, 0), audio);
    check(near(audio[0], {}) && near(audio[960], {0, cross}) && near(audio[1920], {0, cross * 0.45f}) &&
          near(audio[24000], {same, 0}) && near(audio[48000], {same * 0.30f, 0}), "independent echo lanes and feedback");
    std::fill(audio.begin(), audio.end(), Frame{});
    audio[0].r = 1;
    engine->process(m.effects.rack(2, 0), audio);
    check(near(audio[0], {0, 0.5f}) && near(audio[961], {0, same / 4}) &&
          near(audio[962], {0, same / 4}) && near(audio[24000], {cross / 2, 0}), "fractional echo, dry once");

    // A scalar reference, independent of the history ring and slice size.
    // End the first run mid-slice, clear it, then wrap the ring twice.
    const auto ir = m.effects.rack(1, 0);
    std::fill(audio.begin(), audio.end(), Frame{0.5f, -0.25f});
    engine->process(ir, std::span(audio).first(8191));
    engine->clear(ir);
    audio.resize(12345);
    for (std::size_t i = 0; i < audio.size(); ++i)
        audio[i] = {float(i % 17) / 32, -float(i % 13) / 16};
    const auto original = audio;
    std::size_t at = 0;
    for (const auto length : {1u, 127u, 131u, 480u, 2048u, 19u, 8192u}) {
        engine->process(ir, std::span(audio).subspan(at, length));
        at += length;
    }
    engine->process(ir, std::span(audio).subspan(at));
    for (std::size_t i = 0; i < audio.size(); ++i) {
        Frame expected{};
        for (const auto& tap : fx::earlyTaps) {
            if (i < tap.delay) break;
            const auto s = original[i - tap.delay];
            expected.l += s.l * tap.fromLeft.l + s.r * tap.fromRight.l;
            expected.r += s.l * tap.fromLeft.r + s.r * tap.fromRight.r;
        }
        check(near(audio[i], expected), "short IR per-frame parity after hard reset");
    }
    for (unsigned i = 3; i < fx::maxDelays; ++i) attach(m, i, 0, {{L"shortIR", 0, 0, {18}}});
    fx::Draft extra;
    check(append(extra, {L"dualEcho", 0, 0, {20, 20, 45, 45, 0}}) &&
          !m.effects.attach(fx::bus, 0, extra), "shared history cap even at zero wet");
}

void spatialResets() {
    const auto patch = [](double wet) {
        Matrix m;
        m.inputs = m.outputs = 2;
        m.sends[0][0] = m.sends[1][1] = {1, 1};
        attach(m, 0, 0, {{L"dualEcho", 0, 0, {20, 33, 30, 15, wet}}});
        attach(m, fx::bus, 0, {{L"shortIR", 0, 0, {wet}}});
        return m;
    };
    auto delay = std::make_unique<SyncBank>();
    for (int test = 0; test < 7; ++test) {
        auto mixer = std::make_unique<Mixer>();
        auto plan = patch(50);
        plan.alignment[0] = {17 * (rate / 1000), delay.get()};
        mixer->apply(plan);
        Block voice, music, out, other, zero{};
        voice.fill({0.2f, -0.1f});
        music.fill({0.12f, 0.05f});
        const auto tick = [&](const Block& in) {
            mixer->capture(0, in);
            mixer->capture(1, music);
            mixer->render(0, out);
            mixer->render(1, other);
        };
        for (int i = 0; i < 18; ++i) tick(voice);
        check(out.back().l > 0.02f, "live effects warm");
        if (test < 2) mixer->replacePort(0, test == 1);
        else if (test == 2) mixer->discontinuity(0);
        else if (test >= 5) {
            auto invalid = plan;
            if (test == 5) invalid.alignment[0].storage = nullptr;
            else invalid.alignment[0].frames = maxSyncFrames + 1;
            mixer->apply(invalid);
            tick(voice);
            for (auto s : out) check(s.l == 0 && s.r == 0, "invalid alignment silences wet bus too");
            mixer->apply(plan);
        } else {
            auto closed = plan;
            if (test == 3) closed.sends[0][0] = {};
            else closed.effects = patch(0).effects;
            auto pending = plan;
            pending.replace(closed);
            pending.replace(plan);
            mixer->apply(pending);
        }
        for (int k = 0; k < 32; ++k) {
            tick(zero);
            for (auto s : out) check(s.l == 0 && s.r == 0, "no stale echo, FIR slice or sync tail");
            for (auto s : other) check(near(s, music.front()), "independent route uninterrupted");
        }
    }
}

void sharedSource() {
    // A steady DC input makes even a one-sample high-pass restart visible.
    // Only the second route changes, including two edits in one period.
    for (bool onBus : {false, true}) {
        Matrix dry;
        dry.inputs = 1;
        dry.outputs = 2;
        dry.processing[0].highPass = true;
        dry.sends[0][0] = dry.sends[0][1] = {1, 1};
        auto wet = dry;
        if (onBus) attach(wet, fx::bus, 1, {{L"shortIR", 0, 0, {18}}});
        else attach(wet, 0, 1, {{L"dualEcho", 0, 0, {120, 210, 30, 15, 20}}});
        InputBranches branches;
        branches.prepare(wet);
        auto mixer = std::make_unique<Mixer>(&branches), reference = std::make_unique<Mixer>();
        mixer->apply(wet);
        reference->apply(dry);
        Block input, actual, expected, other;
        input.fill({0.2f, -0.1f});
        for (unsigned n = 0; n < 22; ++n) {
            if (n == 6) mixer->apply(dry);
            if (n == 10) mixer->apply(wet);
            if (n == 14) {
                auto pending = wet;
                pending.replace(dry);
                pending.replace(wet);
                mixer->apply(pending);
            }
            mixer->capture(0, input);
            reference->capture(0, input);
            mixer->render(0, actual);
            reference->render(0, expected);
            mixer->render(1, other);
            reference->render(1, other);
            for (unsigned k = 0; k < period; ++k)
                check(actual[k].l == expected[k].l && actual[k].r == expected[k].r,
                      "editing another send or bus restarted the shared high pass");
        }
    }
}

void siblingHistory() {
    // Removing an earlier insert changes the compiler's dense numbering.
    // The same downstream rack on another output must keep its own tail.
    auto make = [](bool echo) {
        Matrix m;
        m.inputs = m.outputs = 2;
        m.sends[0][0] = m.sends[1][1] = {1, 1};
        if (echo) attach(m, 0, 0, {{L"dualEcho", 0, 0, {20, 40, 30, 15, 18}}});
        attach(m, fx::bus, 1, {{L"highpass", 0, 0, {100}}, {L"shortIR", 1, 0, {35}}});
        return m;
    };
    auto m = make(true);
    auto mixer = std::make_unique<Mixer>(), reference = std::make_unique<Mixer>();
    mixer->apply(m);
    reference->apply(m);
    Block input, other, actual, expected;
    other.fill({0.125f, 0.0625f});
    for (unsigned n = 0; n < 40; ++n) {
        if (n == 12 || n == 22 || n == 31) {
            m.replace(make(n == 22));
            mixer->apply(m);
            m.restart = {};
        }
        for (unsigned k = 0; k < period; ++k) input[k] = {float((k + n) % 41) / 256, -float(k % 13) / 128};
        for (auto* run : {mixer.get(), reference.get()}) {
            run->capture(0, other);
            run->capture(1, input);
            Block discarded;
            run->render(0, discarded);
            run->render(1, run == mixer.get() ? actual : expected);
        }
        for (unsigned k = 0; k < period; ++k)
            check(actual[k].l == expected[k].l && actual[k].r == expected[k].r,
                  "renumbered insert interrupted the independent wet bus");
    }
    // The private comparison appends new inserts to a copy of this plan.
    auto extended = m.effects;
    fx::Draft insert;
    check(append(insert, {L"delay", 0, 0, {13, 0, 100}}) && extended.attach(0, 1, insert), "extend sparse plan");
    const auto extra = extended.rack(0, 1).front();
    for (auto& node : extended.rack(fx::bus, 1))
        check(node.slot != extra.slot && node.history != extra.history, "sparse slot reuse collided");
}

void reorderFullPlan() {
    // Exercise node 63 and history 7. Repeatedly repack all eight racks
    // in a new order while changing one kind on one send at a time.
    Matrix previous;
    previous.inputs=8;
    previous.outputs=1;
    std::array<bool,8> room{};
    for (unsigned pass=0;pass<24;++pass) {
        Matrix next;
        next.inputs=8;
        next.outputs=1;
        const unsigned changed=pass%8;
        room[changed]=!room[changed];
        for (unsigned k=0;k<8;++k) {
            unsigned i=(7-k+pass*3)%8;
            fx::Draft rack;
            if (room[i]) check(append(rack,{L"shortIR",0,0,{18}}),"full IR");
            else check(append(rack,{L"dualEcho",0,0,{120,210,30,15,20}}),"full echo");
            for (unsigned n=1;n<8;++n)
                check(rack.append(L"invert",n,0,{}),"full processor chain");
            check(next.effects.attach(i,0,rack),"full plan");
            next.sends[i][0]={1,1};
        }
        Matrix pending=previous;
        pending.replace(next);
        std::array<bool,fx::maxNodes> nodes{};
        std::array<bool,fx::maxDelays> histories{};
        for (unsigned i=0;i<8;++i) {
            const auto rack=pending.effects.rack(i,0);
            const auto before=previous.effects.rack(i,0);
            for (unsigned n=0;n<8;++n) {
                const auto& op=rack[n];
                check(op.slot<nodes.size() && !nodes[op.slot],"duplicate state at capacity");
                nodes[op.slot]=true;
                if (!n) {
                    check(op.history<histories.size() && !histories[op.history],"duplicate history at capacity");
                    histories[op.history]=true;
                } else check(op.history==fx::maxDelays,"unexpected extra history");
                if (pass && i!=changed)
                    check(op.slot==before[n].slot && op.history==before[n].history && !pending.restart[i][0],
                          "unchanged rack moved at capacity");
            }
        }
        previous=pending;
        previous.restart={};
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
// A zero-wet phaser is an exact dry bypass, but its all-pass state must not
// leak the pre-bypass signal back into the mix when wet is enabled later.
void phaserWetBoundary() {
    const auto route = [](double wet) {
        Matrix m;
        m.inputs = m.outputs = 1;
        m.sends[0][0] = {1, 1};
        fx::Draft draft;
        check(append(draft, {L"phaser", 0, 0, {5, 100, wet}}), "valid phaser instruction");
        check(m.effects.attach(0, 0, draft), "attach phaser rack");
        return m;
    };
    const auto dry = route(0), wet = route(50), wider = route(70);
    check(fx::rewired(dry.effects.rack(0, 0), wet.effects.rack(0, 0)),
          "enabling phaser wet is a bypass boundary");
    check(fx::rewired(wet.effects.rack(0, 0), dry.effects.rack(0, 0)),
          "zeroing phaser wet is a bypass boundary");
    check(!fx::rewired(wet.effects.rack(0, 0), wider.effects.rack(0, 0)),
          "nonzero phaser wet edits preserve running state");

    auto mixer = std::make_unique<Mixer>();
    mixer->apply(dry);
    Block input, output, zero{};
    for (unsigned k = 0; k < period; ++k)
        input[k] = {float((k % 17) + 1) / 64, -float((k % 13) + 1) / 64};
    for (int n = 0; n < 10; ++n) {
        mixer->capture(0, input);
        mixer->render(0, output);
    }
    bool exact = true;
    for (unsigned k = 0; k < period; ++k)
        exact = exact && output[k].l == input[k].l && output[k].r == input[k].r;
    check(exact, "zero-wet phaser bypass is bit-exact");

    // Drain the source lookahead while still dry so the next check observes
    // phaser state rather than unrendered source frames crossing the edit.
    for (int n = 0; n < 4; ++n) {
        mixer->capture(0, zero);
        mixer->render(0, output);
    }
    mixer->apply(wet);
    float stale = 0;
    for (int n = 0; n < 8; ++n) {
        mixer->capture(0, zero);
        mixer->render(0, output);
        for (const auto s : output)
            stale = std::max(stale, std::max(std::abs(s.l), std::abs(s.r)));
    }
    check(stale == 0, "enabling phaser wet emits no stale all-pass tail");

    for (int n = 0; n < 3; ++n) {
        mixer->capture(0, input);
        mixer->render(0, output);
    }
    mixer->apply(wider);
    mixer->capture(0, zero);
    mixer->render(0, output);
    float tail = 0;
    for (const auto s : output) {
        check(std::isfinite(s.l) && std::isfinite(s.r), "edited phaser wet output finite");
        tail = std::max(tail, std::max(std::abs(s.l), std::abs(s.r)));
    }
    check(tail > 0, "nonzero phaser wet edit keeps running all-pass state");

    const auto routes = [](double wetA, double wetB) {
        Matrix m;
        m.inputs = m.outputs = 2;
        m.sends[0][0] = m.sends[1][1] = {1, 1};
        fx::Draft a, b;
        check(append(a, {L"phaser", 0, 0, {5, 100, wetA}}), "valid route A phaser");
        check(append(b, {L"phaser", 0, 0, {5, 100, wetB}}), "valid route B phaser");
        check(m.effects.attach(0, 0, a) && m.effects.attach(1, 1, b), "attach independent phaser routes");
        return m;
    };
    auto live = std::make_unique<Mixer>(), reference = std::make_unique<Mixer>();
    const auto start = routes(0, 50);
    live->apply(start);
    reference->apply(start);
    Block inA, inB, outA, refA, outB, refB;
    for (unsigned k = 0; k < period; ++k) {
        inA[k] = {float((k % 7) + 1) / 32, 0};
        inB[k] = {0, -float((k % 11) + 1) / 32};
    }
    for (int n = 0; n < 8; ++n) {
        for (auto* run : {live.get(), reference.get()}) {
            run->capture(0, inA);
            run->capture(1, inB);
            run->render(0, outA);
            run->render(1, outB);
        }
    }
    inA.fill({});
    for (int n = 0; n < 4; ++n) {
        for (auto* run : {live.get(), reference.get()}) {
            run->capture(0, inA);
            run->capture(1, inB);
            run->render(0, outA);
            run->render(1, outB);
        }
    }
    live->apply(routes(50, 50));
    stale = 0;
    bool isolated = true;
    for (int n = 0; n < 8; ++n) {
        live->capture(0, inA);
        live->capture(1, inB);
        live->render(0, outA);
        live->render(1, outB);
        reference->capture(0, inA);
        reference->capture(1, inB);
        reference->render(0, refA);
        reference->render(1, refB);
        for (const auto s : outA)
            stale = std::max(stale, std::max(std::abs(s.l), std::abs(s.r)));
        for (unsigned k = 0; k < period; ++k)
            isolated = isolated && outB[k].l == refB[k].l && outB[k].r == refB[k].r;
    }
    check(stale == 0, "route A phaser boundary reset clears its stale tail");
    check(isolated, "editing route A phaser does not reset route B state");
}

// The portable Engine entry receives racks directly, without Mixer::apply or
// fx::rewired. Its zero-wet phaser path must still clear its own state and
// restart from a fresh baseline without touching neighboring processors.
void phaserEngineBypass() {
    const auto route = [](double wet) {
        Matrix m;
        m.inputs = m.outputs = 1;
        m.sends[0][0] = {1, 1};
        fx::Draft draft;
        check(append(draft, {L"phaser", 0, 0, {5, 100, wet}}), "valid direct phaser instruction");
        check(m.effects.attach(0, 0, draft), "attach direct phaser rack");
        return m;
    };
    const auto dry = route(0), wet = route(50), wider = route(70);
    const auto dryRack = dry.effects.rack(0, 0), wetRack = wet.effects.rack(0, 0);
    const auto widerRack = wider.effects.rack(0, 0);
    Block input, output;
    for (unsigned k = 0; k < period; ++k)
        input[k] = {float((k % 17) + 1) / 64, -float((k % 13) + 1) / 64};

    auto engine = std::make_unique<fx::Engine>();
    bool exact = true;
    for (int n = 0; n < 8; ++n) {
        output = input;
        engine->process(dryRack, output);
        for (unsigned k = 0; k < period; ++k)
            exact = exact && output[k].l == input[k].l && output[k].r == input[k].r;
    }
    check(exact, "direct engine zero-wet phaser bypass is bit-exact");

    auto fresh = std::make_unique<fx::Engine>();
    bool matchesFresh = true;
    float stale = 0;
    for (int n = 0; n < 8; ++n) {
        Block staleBlock{}, freshBlock{};
        engine->process(wetRack, staleBlock);
        fresh->process(wetRack, freshBlock);
        for (unsigned k = 0; k < period; ++k) {
            matchesFresh = matchesFresh &&
                staleBlock[k].l == freshBlock[k].l && staleBlock[k].r == freshBlock[k].r;
            stale = std::max(stale, std::max(std::abs(staleBlock[k].l), std::abs(staleBlock[k].r)));
        }
    }
    check(stale == 0, "direct engine enabling phaser wet emits no stale all-pass tail");
    check(matchesFresh, "direct engine phaser reopen matches a fresh baseline");

    for (int n = 0; n < 3; ++n) {
        output = input;
        engine->process(wetRack, output);
    }
    for (int n = 0; n < 4; ++n) {
        output = input;
        engine->process(dryRack, output);
        for (unsigned k = 0; k < period; ++k)
            check(output[k].l == input[k].l && output[k].r == input[k].r,
                  "direct engine active phaser zero-wet bypass is bit-exact");
    }
    auto reopened = std::make_unique<fx::Engine>();
    matchesFresh = true;
    for (int n = 0; n < 8; ++n) {
        Block liveBlock{}, freshBlock{};
        engine->process(wetRack, liveBlock);
        reopened->process(wetRack, freshBlock);
        for (unsigned k = 0; k < period; ++k)
            matchesFresh = matchesFresh &&
                liveBlock[k].l == freshBlock[k].l && liveBlock[k].r == freshBlock[k].r;
    }
    check(matchesFresh, "direct engine active phaser bypass clears before reopening");

    auto continuous = std::make_unique<fx::Engine>();
    for (int n = 0; n < 3; ++n) {
        output = input;
        continuous->process(wetRack, output);
    }
    Block tail{};
    continuous->process(widerRack, tail);
    float tailPeak = 0;
    for (const auto s : tail) {
        check(std::isfinite(s.l) && std::isfinite(s.r), "direct engine nonzero phaser edit finite");
        tailPeak = std::max(tailPeak, std::max(std::abs(s.l), std::abs(s.r)));
    }
    check(tailPeak > 0, "direct engine nonzero phaser wet edit keeps running all-pass state");

    Matrix hp, hpPhaser;
    attach(hp, 0, 0, {{L"highpass", 0, 0, {1000}}});
    attach(hpPhaser, 0, 0, {{L"highpass", 0, 0, {1000}},
                            {L"phaser", 1, 0, {5, 100, 0}}});
    auto reference = std::make_unique<fx::Engine>(), neighbor = std::make_unique<fx::Engine>();
    bool neighborExact = true;
    for (int n = 0; n < 4; ++n) {
        Block referenceBlock = input, neighborBlock = input;
        reference->process(hp.effects.rack(0, 0), referenceBlock);
        neighbor->process(hpPhaser.effects.rack(0, 0), neighborBlock);
        for (unsigned k = 0; k < period; ++k)
            neighborExact = neighborExact &&
                referenceBlock[k].l == neighborBlock[k].l && referenceBlock[k].r == neighborBlock[k].r;
    }
    check(neighborExact, "zero-wet phaser bypass preserves neighboring node state");
}

// Direct Engine calls do not pass through Mixer::apply or fx::rewired. Every
// history effect must therefore treat its own zero-wet boundary as a local
// bypass, clearing only that node's state and history once without touching
// neighboring processors or other routes.
void historyWetEngineBypass() {
    struct Case {
        std::wstring_view name;
        std::vector<double> params;
    };
    const std::array<Case, 6> cases{{
        {L"delay", {5, 60, 50}},
        {L"reverb", {50, 50, 50}},
        {L"chorus", {2, 6, 50}},
        {L"flanger", {1, 2, 60, 50}},
        {L"dualEcho", {20, 35, 30, 15, 50}},
        {L"shortIR", {50}}
    }};
    const auto withWet = [](const std::vector<double>& params, double wet) {
        auto next = params;
        if (!next.empty()) next.back() = wet;
        return next;
    };
    Block input;
    for (unsigned k = 0; k < period; ++k)
        input[k] = {float((k % 17) + 1) / 64, -float((k % 13) + 1) / 64};

    for (const auto& c : cases) {
        const auto verify = [&](bool pass, const char* what) {
            if (!pass) {
                std::cerr << "history effect case " << (&c - cases.data()) << ": " << what << '\n';
                std::exit(1);
            }
        };
        const auto route = [&](double wet) {
            Matrix m;
            m.inputs = m.outputs = 1;
            m.sends[0][0] = {1, 1};
            fx::Draft draft;
            const Op op{c.name, 0, 0, withWet(c.params, wet)};
            check(append(draft, op), "valid direct history instruction");
            check(m.effects.attach(0, 0, draft), "attach direct history rack");
            return m;
        };
        const auto dry = route(0), wet = route(50), wider = route(70);
        const auto dryRack = dry.effects.rack(0, 0), wetRack = wet.effects.rack(0, 0);
        const auto widerRack = wider.effects.rack(0, 0);

        auto cold = std::make_unique<fx::Engine>();
        bool exact = true;
        for (int n = 0; n < 8; ++n) {
            Block output = input;
            cold->process(dryRack, output);
            for (unsigned k = 0; k < period; ++k)
                exact = exact && output[k].l == input[k].l && output[k].r == input[k].r;
        }
        verify(exact, "direct engine zero-wet history bypass is bit-exact");

        auto engine = std::make_unique<fx::Engine>();
        for (int n = 0; n < 8; ++n) {
            Block block = input;
            engine->process(wetRack, block);
        }
        for (int n = 0; n < 4; ++n) {
            Block block = input;
            engine->process(dryRack, block);
            for (unsigned k = 0; k < period; ++k)
                verify(block[k].l == input[k].l && block[k].r == input[k].r,
                       "active history zero-wet bypass is bit-exact");
        }
        float stale = 0;
        for (int n = 0; n < 10; ++n) {
            Block block{};
            engine->process(wetRack, block);
            for (const auto s : block)
                stale = std::max(stale, std::max(std::abs(s.l), std::abs(s.r)));
        }
        verify(stale == 0, "zero-wet history bypass emits no stale tail");

        auto reopened = std::make_unique<fx::Engine>();
        for (int n = 0; n < 8; ++n) {
            Block block = input;
            reopened->process(wetRack, block);
        }
        for (int n = 0; n < 4; ++n) {
            Block block = input;
            reopened->process(dryRack, block);
        }
        auto fresh = std::make_unique<fx::Engine>();
        bool matchesFresh = true;
        for (int n = 0; n < 10; ++n) {
            Block liveBlock = input, freshBlock = input;
            reopened->process(wetRack, liveBlock);
            fresh->process(wetRack, freshBlock);
            for (unsigned k = 0; k < period; ++k)
                matchesFresh = matchesFresh &&
                    liveBlock[k].l == freshBlock[k].l && liveBlock[k].r == freshBlock[k].r;
        }
        verify(matchesFresh, "history bypass reopens from a fresh baseline");

        auto continuous = std::make_unique<fx::Engine>();
        for (int n = 0; n < 8; ++n) {
            Block block = input;
            continuous->process(wetRack, block);
        }
        bool finite = true;
        float tail = 0;
        for (int n = 0; n < 2; ++n) {
            Block block{};
            continuous->process(widerRack, block);
            for (const auto s : block) {
                finite = finite && std::isfinite(s.l) && std::isfinite(s.r);
                tail = std::max(tail, std::max(std::abs(s.l), std::abs(s.r)));
            }
        }
        verify(finite, "nonzero history wet edit stays finite");
        verify(tail > 0, "nonzero history wet edit keeps running state");

        Matrix hp, hpWet, hpDry;
        attach(hp, 0, 0, {{L"highpass", 0, 0, {1000}}});
        attach(hpWet, 0, 0, {{L"highpass", 0, 0, {1000}},
                             Op{c.name, 1, 0, withWet(c.params, 50)}});
        attach(hpDry, 0, 0, {{L"highpass", 0, 0, {1000}},
                             Op{c.name, 1, 0, withWet(c.params, 0)}});
        auto neighbor = std::make_unique<fx::Engine>(), reference = std::make_unique<fx::Engine>();
        for (int n = 0; n < 8; ++n) {
            Block liveBlock = input, referenceBlock = input;
            neighbor->process(hpWet.effects.rack(0, 0), liveBlock);
            reference->process(hp.effects.rack(0, 0), referenceBlock);
        }
        bool neighborExact = true;
        for (int n = 0; n < 4; ++n) {
            Block liveBlock = input, referenceBlock = input;
            neighbor->process(hpDry.effects.rack(0, 0), liveBlock);
            reference->process(hp.effects.rack(0, 0), referenceBlock);
            for (unsigned k = 0; k < period; ++k)
                neighborExact = neighborExact &&
                    liveBlock[k].l == referenceBlock[k].l && liveBlock[k].r == referenceBlock[k].r;
        }
        verify(neighborExact, "zero-wet history bypass preserves neighboring node state");

        const auto routes = [&](double wetA) {
            Matrix m;
            m.inputs = m.outputs = 2;
            m.sends[0][0] = m.sends[1][1] = {1, 1};
            fx::Draft a, b;
            const Op opA{c.name, 0, 0, withWet(c.params, wetA)};
            const Op opB{c.name, 0, 0, withWet(c.params, 50)};
            check(append(a, opA) && append(b, opB), "valid independent history routes");
            check(m.effects.attach(0, 0, a) && m.effects.attach(1, 1, b),
                  "attach independent history routes");
            return m;
        };
        const auto twoWet = routes(50), twoDry = routes(0);
        auto live = std::make_unique<fx::Engine>(), routeReference = std::make_unique<fx::Engine>();
        Block inputB;
        for (unsigned k = 0; k < period; ++k)
            inputB[k] = {0, -float((k % 11) + 1) / 32};
        bool routeExact = true;
        for (int n = 0; n < 16; ++n) {
            Block outputA = input, outputB = inputB, expectedB = inputB;
            if (n < 5 || n >= 9) live->process(twoWet.effects.rack(0, 0), outputA);
            else live->process(twoDry.effects.rack(0, 0), outputA);
            live->process(twoWet.effects.rack(1, 1), outputB);
            routeReference->process(twoWet.effects.rack(1, 1), expectedB);
            for (unsigned k = 0; k < period; ++k)
                routeExact = routeExact &&
                    outputB[k].l == expectedB[k].l && outputB[k].r == expectedB[k].r;
        }
        verify(routeExact, "zero-wet history bypass preserves another route");
    }
}

// New boundaries around the local zero-wet reset: a continuous nonzero wet
// edit keeps the running state exact, an unrelated muted or bypassed route
// cannot erase another route's history, and a coalesced wet-zero-wet update
// still clears a boundary exactly once.
void historyWetContinuity() {
    struct Case {
        std::wstring_view name;
        std::vector<double> params;
    };
    const std::array<Case, 6> cases{{
        {L"delay", {13, 55, 40}},
        {L"reverb", {45, 35, 55}},
        {L"chorus", {3, 5, 45}},
        {L"flanger", {2, 3, 65, 55}},
        {L"dualEcho", {25, 45, 35, 20, 45}},
        {L"shortIR", {60}}
    }};
    const auto withWet = [](const std::vector<double>& params, double wet) {
        auto next = params;
        if (!next.empty()) next[next.size() - 1] = wet;
        return next;
    };
    Block input;
    for (unsigned n = 0; n < period; ++n)
        input[n] = {0.03f + float((n % 19) + 1) / 320,
                    -0.02f - float((n * 3 % 11) + 1) / 256};
    Block zero{};

    for (const auto& c : cases) {
        const auto verify = [&](bool pass, const char* what) {
            if (!pass) {
                std::cerr << "history continuity case " << (&c - cases.data()) << ": " << what << '\n';
                std::exit(1);
            }
        };
        const auto plan = [&](double wetA, double wetB) {
            Matrix m;
            m.inputs = m.outputs = 2;
            m.sends[0][0] = m.sends[1][1] = {1, 1};
            fx::Draft a, b;
            const Op opA{c.name, 0, 0, withWet(c.params, wetA)};
            const Op opB{c.name, 0, 0, withWet(c.params, wetB)};
            check(append(a, opA) && append(b, opB), "valid continuity history instructions");
            check(m.effects.attach(0, 0, a) && m.effects.attach(1, 1, b),
                  "attach continuity history routes");
            return m;
        };
        const auto running = plan(45, 45), edited = plan(65, 45);
        const auto dry = plan(0, 45), allDry = plan(0, 0);
        const auto rackA = running.effects.rack(0, 0), rackB = running.effects.rack(1, 1);
        const auto editA = edited.effects.rack(0, 0);
        check(rackA.front().slot != rackB.front().slot &&
              rackA.front().history != rackB.front().history,
              "history routes have distinct node slots and storage");

        auto live = std::make_unique<fx::Engine>(), continuous = std::make_unique<fx::Engine>();
        for (int n = 0; n < 6; ++n) {
            Block liveA = input, liveB = input, contA = input, contB = input;
            live->process(rackA, liveA);
            live->process(rackB, liveB);
            continuous->process(editA, contA);
            continuous->process(rackB, contB);
        }
        bool editExact = true;
        float editedTail = 0;
        for (int n = 0; n < 3; ++n) {
            Block a = zero, b = zero, expected = zero;
            live->process(editA, a);
            continuous->process(editA, expected);
            live->process(rackB, b);
            for (unsigned k = 0; k < period; ++k) {
                editExact = editExact && a[k].l == expected[k].l && a[k].r == expected[k].r;
                editedTail = std::max(editedTail, std::max(std::abs(a[k].l), std::abs(a[k].r)));
            }
        }
        verify(editExact, "nonzero wet edit keeps the running state exact");
        verify(editedTail > 0, "nonzero wet edit retains a live tail");

        auto mixed = std::make_unique<Mixer>(), reference = std::make_unique<Mixer>();
        mixed->apply(running);
        reference->apply(running);
        Block outA, outB, refB, other{};
        for (int n = 0; n < 8; ++n) {
            mixed->capture(0, input);
            mixed->capture(1, input);
            mixed->render(0, outA);
            mixed->render(1, outB);
            reference->capture(0, other);
            reference->capture(1, input);
            reference->render(0, outA);
            reference->render(1, refB);
        }
        bool isolated = true;
        for (int n = 0; n < 12; ++n) {
            // Muting route A and later bypassing it must not clear route B.
            if (n >= 3 && n < 6) mixed->capture(0, zero);
            else if (n >= 6 && n < 9) mixed->capture(0, input);
            else mixed->capture(0, input);
            mixed->capture(1, input);
            if (n < 3 || n >= 9) mixed->render(0, outA);
            else if (n < 6) mixed->render(0, outA);
            else {
                mixed->apply(dry);
                mixed->render(0, outA);
                mixed->apply(running);
            }
            mixed->render(1, outB);
            reference->capture(0, other);
            reference->capture(1, input);
            reference->render(0, outA);
            reference->render(1, refB);
            for (unsigned k = 0; k < period; ++k)
                isolated = isolated && outB[k].l == refB[k].l && outB[k].r == refB[k].r;
        }
        verify(isolated, "muted and bypassed route leaves another route history intact");

        auto coalesced = std::make_unique<Mixer>();
        coalesced->apply(running);
        for (int n = 0; n < 10; ++n) {
            coalesced->capture(0, input);
            coalesced->capture(1, input);
            coalesced->render(0, outA);
            coalesced->render(1, outB);
        }
        auto pending = running;
        pending.replace(allDry);
        pending.replace(running);
        coalesced->apply(pending);
        bool cleared = true;
        for (int n = 0; n < 6; ++n) {
            coalesced->capture(0, zero);
            coalesced->capture(1, zero);
            coalesced->render(0, outA);
            coalesced->render(1, outB);
            for (const auto s : outA) cleared = cleared && s.l == 0 && s.r == 0;
            for (const auto s : outB) cleared = cleared && s.l == 0 && s.r == 0;
        }
        verify(cleared, "coalesced zero-wet edit clears the history boundary once");
    }
}

// Legal parameter continuation and independent state for gate, limiter and
// voiceColor. Lowering gate hold must stop a stale countdown, Engine::clear
// resets only its own route, and malformed input recovers without poisoning
// another route.
void dynamicsStateIsolation() {
    const auto gateWithHold = [](double hold) {
        Matrix m;
        m.inputs = m.outputs = 1;
        m.sends[0][0] = {1, 1};
        attach(m, 0, 0, {{L"gate", 0, 0, {-20, 0, hold, 0, -60}}});
        return m;
    };
    auto mixer = std::make_unique<Mixer>();
    Matrix holdPlan = gateWithHold(1000);
    mixer->apply(holdPlan);
    Block input, output;
    input.fill({0.5f, 0});
    for (int i = 0; i < 6; ++i) {
        mixer->capture(0, input);
        mixer->render(0, output);
    }
    check(near(output.back(), {0.5f, 0}), "gate opens on a loud input");
    input.fill({0.01f, 0});
    for (int i = 0; i < 6; ++i) {
        mixer->capture(0, input);
        mixer->render(0, output);
    }
    check(near(output.back(), {0.01f, 0}), "gate holds a quiet input");
    holdPlan = gateWithHold(0);
    mixer->apply(holdPlan);
    for (int i = 0; i < 3; ++i) {
        mixer->capture(0, input);
        mixer->render(0, output);
    }
    check(near(output.back(), {0.00001f, 0}),
          "lowered gate hold applies instead of retaining the old countdown");
    auto defaultHold = std::make_unique<Mixer>();
    Matrix longHold = gateWithHold(1000);
    defaultHold->apply(longHold);
    input.fill({0.5f, 0});
    for (int i = 0; i < 3; ++i) {
        defaultHold->capture(0, input);
        defaultHold->render(0, output);
    }
    input.fill({0.01f, 0});
    for (int i = 0; i < 8; ++i) {
        defaultHold->capture(0, input);
        defaultHold->render(0, output);
    }
    check(near(output.back(), {0.01f, 0}), "unchanged gate hold still holds");

    Matrix plan;
    plan.inputs = plan.outputs = 3;
    for (unsigned i = 0; i < 3; ++i) plan.sends[i][i] = {1, 1};
    attach(plan, 0, 0, {{L"gate", 0, 0, {-20, 0, 12, 20, -30}}});
    attach(plan, 1, 1, {{L"limiter", 0, 0, {-20, 100}}});
    attach(plan, 2, 2, {{L"voiceColor", 0, 0, {0.25, 0.75}}});
    const auto gate = plan.effects.rack(0, 0);
    const auto limiter = plan.effects.rack(1, 1);
    const auto voice = plan.effects.rack(2, 2);
    check(gate.front().slot != limiter.front().slot &&
          limiter.front().slot != voice.front().slot &&
          gate.front().slot != voice.front().slot,
          "dynamics routes own distinct state slots");

    auto engine = std::make_unique<fx::Engine>();
    auto reference = std::make_unique<fx::Engine>();
    auto fresh = std::make_unique<fx::Engine>();
    Block loud, soft, shaped;
    loud.fill({0.6f, -0.2f});
    soft.fill({0.05f, 0.01f});
    for (unsigned n = 0; n < period; ++n)
        shaped[n] = {static_cast<float>(std::sin(n * 0.07)) * 0.25f,
                     static_cast<float>(std::cos(n * 0.11)) * 0.15f};
    for (int i = 0; i < 4; ++i) {
        Block eg = loud, rg = loud, el = loud, rl = loud, ev = shaped, rv = shaped;
        engine->process(gate, eg);
        reference->process(gate, rg);
        engine->process(limiter, el);
        reference->process(limiter, rl);
        engine->process(voice, ev);
        reference->process(voice, rv);
    }
    engine->clear(gate);
    Frame a = soft[0], b = soft[0], c = soft[0];
    fresh->process(gate, std::span(&c, 1));
    engine->process(gate, std::span(&a, 1));
    reference->process(gate, std::span(&b, 1));
    check(a.l == c.l && a.r == c.r, "Engine::clear resets only the requested gate rack");
    check(b.l != a.l || b.r != a.r, "uncleared gate retains its running state");
    bool isolated = true;
    for (int i = 0; i < 8; ++i) {
        Block ea = shaped, ra = shaped, eb = soft, rb = soft;
        engine->process(limiter, ea);
        reference->process(limiter, ra);
        engine->process(voice, eb);
        reference->process(voice, rb);
        for (unsigned n = 0; n < period; ++n)
            isolated = isolated && ea[n].l == ra[n].l && ea[n].r == ra[n].r &&
                       eb[n].l == rb[n].l && eb[n].r == rb[n].r;
    }
    check(isolated, "clearing one route leaves limiter and voiceColor state exact");
    engine->clear(limiter);
    Frame la = loud[0], lb = loud[0];
    fresh->process(limiter, std::span(&lb, 1));
    engine->process(limiter, std::span(&la, 1));
    check(la.l == lb.l && la.r == lb.r, "Engine::clear resets limiter state");

    for (const auto rack : {gate, limiter, voice}) {
        auto clean = std::make_unique<fx::Engine>();
        Block bad{}, recovered{};
        bad.fill({0, 0});
        bad[1] = {std::numeric_limits<float>::quiet_NaN(),
                  std::numeric_limits<float>::infinity()};
        bad[2] = {-std::numeric_limits<float>::infinity(), std::numeric_limits<float>::max()};
        clean->process(rack, bad);
        for (const auto s : bad)
            check(std::isfinite(s.l) && std::isfinite(s.r) &&
                  std::abs(s.l) <= 65536.f && std::abs(s.r) <= 65536.f,
                  "dynamics output stays finite on malformed input");
        for (int i = 0; i < 10; ++i) {
            recovered.fill({0.2f, 0.05f});
            clean->process(rack, recovered);
        }
        check(std::isfinite(recovered.back().l) && std::isfinite(recovered.back().r) &&
              std::abs(recovered.back().l) > 0.01f,
              "dynamics recovers after malformed input");
    }
}

// A neutral voiceColor (both color gains zero) passes bounded dry samples
// bit-for-bit, including signed zero and subnormals, while its two split
// filters keep tracking input so a later nonzero edit stays continuous.
void neutralVoiceColor() {
    const auto exact = [](Frame a, Frame b) {
        return std::bit_cast<std::uint32_t>(a.l) == std::bit_cast<std::uint32_t>(b.l) &&
               std::bit_cast<std::uint32_t>(a.r) == std::bit_cast<std::uint32_t>(b.r);
    };
    const auto bounded = [](float x) {
        if (std::abs(x) <= 65536.f) return x;
        if (!std::isfinite(x)) return 0.f;
        return x < 0 ? -65536.f : 65536.f;
    };
    Matrix neutral, neutralNegZero, colored, tilt, bright;
    attach(neutral, 0, 0, {{L"voiceColor", 0, 0, {0, 0}}});
    attach(neutralNegZero, 0, 0, {{L"voiceColor", 0, 0, {-0.0, 0.0}}});
    attach(colored, 0, 0, {{L"voiceColor", 0, 0, {0.25, 0.75}}});
    attach(tilt, 0, 0, {{L"voiceColor", 0, 0, {0.25, 0}}});
    attach(bright, 0, 0, {{L"voiceColor", 0, 0, {0, 0.4}}});
    const auto neutralRack = neutral.effects.rack(0, 0);
    const auto neutralNegRack = neutralNegZero.effects.rack(0, 0);
    const auto coloredRack = colored.effects.rack(0, 0);
    const auto tiltRack = tilt.effects.rack(0, 0);
    const auto brightRack = bright.effects.rack(0, 0);

    auto engine = std::make_unique<fx::Engine>();
    const Frame edge[]{
        {0.f, 0.f}, {-0.f, 0.f}, {0.f, -0.f}, {-0.f, -0.f},
        {std::numeric_limits<float>::denorm_min(), -std::numeric_limits<float>::denorm_min()},
        {65536.f, -65536.f}, {1e30f, -1e30f},
        {std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest()},
        {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()},
        {-std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}
    };
    for (const auto in : edge) {
        Frame out = in;
        engine->process(neutralRack, {&out, 1});
        check(exact(out, {bounded(in.l), bounded(in.r)}),
              "neutral voiceColor preserves sanitized extremes bit-for-bit");
        Frame neg = in;
        engine->process(neutralNegRack, {&neg, 1});
        check(exact(neg, {bounded(in.l), bounded(in.r)}),
              "neutral negative-zero control preserves sanitized extremes");
    }
    std::uint32_t seed = 0x5eed1234u;
    const auto random = [&] {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>(seed >> 8) / 16777216.f * 1.8f - 0.9f;
    };
    Block block;
    for (unsigned n = 0; n < period; ++n) block[n] = {random(), random()};
    Block randomOut = block;
    engine->process(neutralRack, randomOut);
    for (unsigned n = 0; n < period; ++n)
        check(exact(randomOut[n], block[n]), "neutral voiceColor preserves random samples bit-for-bit");

    Frame probe{0.4f, -0.2f};
    Frame changed = probe;
    engine->process(tiltRack, {&changed, 1});
    check(!exact(changed, probe), "tilt-only voiceColor still acts");
    changed = probe;
    engine->process(brightRack, {&changed, 1});
    check(!exact(changed, probe), "brightness-only voiceColor still acts");

    auto live = std::make_unique<fx::Engine>();
    auto reference = std::make_unique<fx::Engine>();
    bool phaseOne = true;
    for (int n = 0; n < 60; ++n) {
        Frame in{random(), random()}, a = in, b = in;
        live->process(coloredRack, {&a, 1});
        reference->process(coloredRack, {&b, 1});
        phaseOne = phaseOne && exact(a, b);
    }
    check(phaseOne, "colored voiceColor baseline is deterministic");
    for (int n = 0; n < 80; ++n) {
        Frame in{random(), random()}, a = in, b = in;
        live->process(neutralRack, {&a, 1});
        reference->process(coloredRack, {&b, 1});
        check(exact(a, in), "neutral phase stays dry while history runs");
    }
    bool continuous = true;
    for (int n = 0; n < 60; ++n) {
        Frame in{random(), random()}, a = in, b = in;
        live->process(coloredRack, {&a, 1});
        reference->process(coloredRack, {&b, 1});
        continuous = continuous && exact(a, b);
    }
    check(continuous, "returning from neutral voiceColor keeps filter history continuous");
}

// FX compressor gain reduction is read-only state from the smoothed gain
// the engine actually applies, keyed by stable DSP slot. It is unavailable
// before processing, after clear/plan change, and for racks never rendered;
// it is never estimated from input or output peaks.
// Direct Engine callers can supply a malformed rack without Plan::attach.
// Out-of-range slots, histories, operand indices or rack length must not
// write fixed arrays; the bounded dry fallback stays finite and deterministic.
void malformedRackBounds() {
    auto engine = std::make_unique<fx::Engine>();
    Block input{}, output{};
    for (unsigned n = 0; n < period; ++n) {
        input[n] = {float((n % 17) + 1) / 32, -float((n % 13) + 1) / 32};
    }
    input[3] = {std::numeric_limits<float>::quiet_NaN(),
                std::numeric_limits<float>::infinity()};
    input[5] = {std::numeric_limits<float>::max(), -std::numeric_limits<float>::max()};
    const auto bounded = [](float x) {
        if (std::abs(x) <= 65536.f) return x;
        if (!std::isfinite(x)) return 0.f;
        return x < 0 ? -65536.f : 65536.f;
    };
    const auto expectDry = [&](const char* what) {
        for (unsigned n = 0; n < period; ++n)
            check(output[n].l == bounded(input[n].l) &&
                  output[n].r == bounded(input[n].r), what);
    };
    fx::Node bad{};
    bad.kind = fx::Kind::delay;
    bad.slot = fx::maxNodes;
    bad.history = fx::maxDelays;
    bad.a = 2;
    output = input;
    engine->process(std::span(&bad, 1), output);
    expectDry("malformed slot/operand/history rack falls back to bounded dry");
    engine->clear(std::span(&bad, 1));
    output = input;
    engine->process(std::span(&bad, 1), output);
    expectDry("malformed rack clear stays bounded");
    std::array<fx::Node, fx::maxLength + 1> oversized{};
    for (auto& node : oversized) node.kind = fx::Kind::invert;
    output = input;
    engine->process(oversized, output);
    expectDry("oversized rack falls back to bounded dry");
}

void compressorReadings() {
    const auto comp = Op{L"compressor", 0, 0, {-20, 2, 0, 100, 0, 0}};
    Matrix matrix;
    attach(matrix, 0, 0, {comp});
    attach(matrix, fx::bus, 0, {Op{L"compressor", 0, 0, {-12, 2, 0, 100, 0, 0}}});
    const auto send = matrix.effects.rack(0, 0), bus = matrix.effects.rack(fx::bus, 0);
    check(send.size() == 1 && bus.size() == 1 && send.front().slot != bus.front().slot, "distinct slots");
    auto engine = std::make_unique<fx::Engine>();
    const auto reading = [&](unsigned slot) { return engine->compressorReading(slot); };
    check(!reading(send.front().slot).live && reading(send.front().slot).gain == 1, "unavailable before audio");
    Block block;
    block.fill({0.05f, 0});
    engine->process(send, block);
    check(reading(send.front().slot).live && std::abs(reading(send.front().slot).gain - 1) < 1e-6f,
          "live, no reduction below threshold");
    check(!reading(bus.front().slot).live, "unprocessed rack stays unavailable");
    block.fill({0.4f, 0});
    engine->process(send, block);
    check(std::abs(reading(send.front().slot).gain - 0.5f) < 1e-6f && near(block.back(), {0.2f, 0}),
          "reading matches the applied 2:1 gain");
    engine->clear(send);
    check(!reading(send.front().slot).live && reading(send.front().slot).gain == 1, "clear drops the reading");
    block.fill({0.4f, 0});
    engine->process(send, block);
    check(reading(send.front().slot).live && std::abs(reading(send.front().slot).gain - 0.5f) < 1e-6f,
          "no stale history after clear");

    Matrix reused;
    attach(reused, 0, 0, {Op{L"delay", 0, 0, {25, 30, 100}}});
    const auto reusedRack = reused.effects.rack(0, 0);
    check(reusedRack.front().slot == send.front().slot, "reused node keeps a shared slot id");
    engine->clear(reusedRack);
    check(!reading(reusedRack.front().slot).live && reading(reusedRack.front().slot).gain == 1,
          "clear drops a reused slot reading");
    Block quiet{};
    engine->process(reusedRack, quiet);
    for (const auto s : quiet) check(s.l == 0 && s.r == 0, "reused slot starts without stale history");

    // Through the Mixer: an unchanged plan preserves a valid reading,
    // changed/removed racks clear, and renders repopulate only processed
    // slots.
    auto mixer = std::make_unique<Mixer>();
    Matrix plan;
    plan.inputs = plan.outputs = 1;
    plan.sends[0][0] = {1, 1};
    attach(plan, 0, 0, {comp});
    const unsigned slot = plan.effects.rack(0, 0).front().slot;
    mixer->apply(plan);
    Block signal, out;
    signal.fill({0.4f, 0});
    const auto tick = [&] { mixer->capture(0, signal); mixer->render(0, out); };
    mixer->readMeters();
    for (int i = 0; i < 5; ++i) tick();
    auto meters = mixer->readMeters();
    check(meters.fxCompressor[slot].live && std::abs(meters.fxCompressor[slot].gain - 0.5f) < 1e-6f,
          "mixer meters carry the FX compressor gain");
    tick();
    mixer->apply(plan);
    auto unchanged = mixer->readMeters();
    check(unchanged.fxCompressor[slot].live &&
          std::abs(unchanged.fxCompressor[slot].gain - 0.5f) < 1e-6f,
          "unchanged plan preserves a live FX reading");
    plan.effects = {};
    mixer->apply(plan);
    mixer->readMeters();
    tick();
    check(!mixer->readMeters().fxCompressor[slot].live, "removed compressor stays unavailable");

    // A coalesced replace deletes one compressor, replaces a history node
    // and reuses the old slot for a fresh compressor. No old tail or gain
    // reading may survive on the new node.
    Matrix before;
    before.inputs = 2;
    before.outputs = 1;
    before.sends[0][0] = before.sends[1][0] = {1, 1};
    attach(before, 0, 0, {comp});
    attach(before, 1, 0, {Op{L"delay", 0, 0, {25, 30, 100}}});
    Matrix after;
    after.inputs = 2;
    after.outputs = 1;
    after.sends[0][0] = after.sends[1][0] = {1, 1};
    attach(after, 1, 0, {comp});
    auto reusedMixer = std::make_unique<Mixer>();
    reusedMixer->apply(before);
    Block first, second, rendered;
    first.fill({0.4f, 0});
    second.fill({0, 0.4f});
    for (int i = 0; i < 6; ++i) {
        reusedMixer->capture(0, first);
        reusedMixer->capture(1, second);
        reusedMixer->render(0, rendered);
    }
    const auto warm = reusedMixer->readMeters();
    check(warm.fxCompressor[0].live && std::abs(warm.fxCompressor[0].gain - 0.5f) < 1e-6f,
          "replacement source compressor is live");
    auto pending = before;
    pending.replace(after);
    reusedMixer->apply(pending);
    check(!reusedMixer->readMeters().fxCompressor[0].live, "reused slot reading drops on replace");
    first.fill({});
    for (int i = 0; i < 8; ++i) {
        reusedMixer->capture(0, first);
        reusedMixer->capture(1, second);
        reusedMixer->render(0, rendered);
    }
    const auto reusedMeters = reusedMixer->readMeters();
    check(reusedMeters.fxCompressor[0].live &&
          std::abs(reusedMeters.fxCompressor[0].gain - 0.5f) < 1e-6f &&
          near(rendered.back(), {0, 0.2f}),
          "new compressor owns the reused slot from a clean state");

    // A timeline resync clears the same engine state as other resets, so
    // the retained meter snapshot must not keep the pre-clear reading.
    auto resyncMixer = std::make_unique<Mixer>();
    Matrix resyncPlan;
    resyncPlan.inputs = resyncPlan.outputs = 1;
    resyncPlan.sends[0][0] = {1, 1};
    attach(resyncPlan, 0, 0, {comp});
    attach(resyncPlan, fx::bus, 0, {comp});
    const auto resyncSend = resyncPlan.effects.rack(0, 0).front().slot;
    const auto resyncBus = resyncPlan.effects.rack(fx::bus, 0).front().slot;
    check(resyncSend != resyncBus, "resync fixture has distinct send and bus slots");
    resyncMixer->apply(resyncPlan);
    signal.fill({0.4f, 0});
    for (int i = 0; i < 6; ++i) {
        resyncMixer->capture(0, signal);
        resyncMixer->render(0, out);
    }
    auto live = resyncMixer->readMeters();
    check(live.fxCompressor[resyncSend].live && live.fxCompressor[resyncBus].live,
          "resync fixture compressors are live");
    for (int i = 0; i < 5; ++i) {
        resyncMixer->capture(0, signal);
        resyncMixer->render(0, out);
    }
    for (int i = 0; i < 12; ++i) resyncMixer->render(0, out);
    auto cleared = resyncMixer->readMeters();
    check(cleared.resyncs > 0, "resync fixture actually resynchronized");
    check(!cleared.fxCompressor[resyncSend].live,
          "resync clear drops the stale send compressor reading");
    check(!cleared.fxCompressor[resyncBus].live ||
          std::abs(cleared.fxCompressor[resyncBus].gain - 1) < 1e-6f,
          "resync clear drops the stale bus compressor reduction");

    // Apply-time cleanup paths: closed route, output reset, input/output
    // rebind, missing output and bus mode change. None may carry a live
    // reduction into the next plan or reroute it to another compressor.
    auto cleanupMixer = std::make_unique<Mixer>();
    Matrix cleanupPlan;
    cleanupPlan.inputs = cleanupPlan.outputs = 1;
    cleanupPlan.sends[0][0] = {1, 1};
    attach(cleanupPlan, 0, 0, {comp});
    attach(cleanupPlan, fx::bus, 0, {comp});
    const auto cleanupSend = cleanupPlan.effects.rack(0, 0).front().slot;
    const auto cleanupBus = cleanupPlan.effects.rack(fx::bus, 0).front().slot;
    check(cleanupSend != cleanupBus, "cleanup fixture has distinct slots");
    cleanupMixer->apply(cleanupPlan);
    signal.fill({0.4f, 0});
    const auto cleanupTick = [&] {
        cleanupMixer->capture(0, signal);
        cleanupMixer->render(0, out);
    };
    for (int i = 0; i < 5; ++i) cleanupTick();
    auto cleanup = cleanupMixer->readMeters();
    check(cleanup.fxCompressor[cleanupSend].live &&
          cleanup.fxCompressor[cleanupBus].live,
          "cleanup fixture is live before changes");
    auto closed = cleanupPlan;
    closed.sends[0][0] = {};
    cleanupMixer->apply(closed);
    cleanup = cleanupMixer->readMeters();
    check(!cleanup.fxCompressor[cleanupSend].live &&
          !cleanup.fxCompressor[cleanupBus].live,
          "closing a route invalidates both compressor readings immediately");
    for (int i = 0; i < 3; ++i) cleanupTick();
    cleanup = cleanupMixer->readMeters();
    check(!cleanup.fxCompressor[cleanupSend].live &&
          !cleanup.fxCompressor[cleanupBus].live,
          "closed route and paused bus keep readings unavailable");
    for (const auto s : out) check(s.l == 0 && s.r == 0, "closed route is silent");

    const auto expectDeadThenLive = [&](const char* dead, const char* live,
                                        auto&& mutate) {
        cleanupMixer->apply(cleanupPlan);
        for (int i = 0; i < 4; ++i) cleanupTick();
        cleanupMixer->readMeters();
        mutate();
        auto reading = cleanupMixer->readMeters();
        check(!reading.fxCompressor[cleanupSend].live &&
              !reading.fxCompressor[cleanupBus].live, dead);
        for (int i = 0; i < 3; ++i) cleanupTick();
        reading = cleanupMixer->readMeters();
        check(reading.fxCompressor[cleanupSend].live &&
              reading.fxCompressor[cleanupBus].live, live);
    };
    expectDeadThenLive("input rebind clears FX compressor readings",
                       "render after input rebind repopulates FX readings",
                       [&] { cleanupMixer->replacePort(0, false); });
    expectDeadThenLive("output rebind clears FX compressor readings",
                       "render after output rebind repopulates FX readings",
                       [&] { cleanupMixer->replacePort(0, true); });
    expectDeadThenLive("bus mode change clears FX compressor readings",
                       "render after bus mode change repopulates FX readings",
                       [&] {
                           auto mono = cleanupPlan;
                           mono.modes[0] = BusMode::mono;
                           cleanupMixer->apply(mono);
                       });
    cleanupMixer->apply(cleanupPlan);
    for (int i = 0; i < 4; ++i) cleanupTick();
    cleanupMixer->readMeters();
    cleanupMixer->disconnectOutput(0);
    cleanup = cleanupMixer->readMeters();
    check(!cleanup.fxCompressor[cleanupSend].live &&
          !cleanup.fxCompressor[cleanupBus].live,
          "disconnected output clears FX compressor readings");
    cleanupTick();
    for (const auto s : out) check(s.l == 0 && s.r == 0, "missing output stays silent");
    check(!cleanupMixer->readMeters().fxCompressor[cleanupBus].live,
          "paused missing output keeps bus reading unavailable");
    cleanupMixer->replacePort(0, true);
    for (int i = 0; i < 3; ++i) cleanupTick();
    cleanup = cleanupMixer->readMeters();
    check(cleanup.fxCompressor[cleanupBus].live,
          "reconnected output repopulates bus reading");

    // Two independent routes: changes or resets on one route must not erase
    // another route's valid live reading, and the disabled route's old
    // reading must not be reused for its replacement.
    Matrix pair;
    pair.inputs = pair.outputs = 2;
    pair.sends[0][0] = pair.sends[1][1] = {1, 1};
    attach(pair, 0, 0, {comp});
    attach(pair, 1, 1, {comp});
    const auto slotA = pair.effects.rack(0, 0).front().slot;
    const auto slotB = pair.effects.rack(1, 1).front().slot;
    check(slotA != slotB, "pair routes own distinct compressor slots");
    auto split = std::make_unique<Mixer>();
    split->apply(pair);
    Block signalA, signalB, renderedA, renderedB;
    signalA.fill({0.4f, 0});
    signalB.fill({0, 0.4f});
    const auto splitTick = [&] {
        split->capture(0, signalA);
        split->capture(1, signalB);
        split->render(0, renderedA);
        split->render(1, renderedB);
    };
    for (int i = 0; i < 5; ++i) splitTick();
    auto both = split->readMeters();
    check(both.fxCompressor[slotA].live && both.fxCompressor[slotB].live,
          "independent routes both report live readings");
    for (int i = 0; i < 2; ++i) splitTick();
    Matrix next = pair;
    next.effects = {};
    attach(next, 0, 0, {Op{L"delay", 0, 0, {25, 30, 100}}});
    attach(next, 1, 1, {comp});
    auto pendingPair = pair;
    pendingPair.replace(next);
    split->apply(pendingPair);
    both = split->readMeters();
    check(!both.fxCompressor[slotA].live && both.fxCompressor[slotB].live &&
          std::abs(both.fxCompressor[slotB].gain - 0.5f) < 1e-6f,
          "unrelated route edits preserve the unaffected live reading");

    split->apply(pair);
    for (int i = 0; i < 2; ++i) splitTick();
    split->replacePort(0, false);
    both = split->readMeters();
    check(!both.fxCompressor[slotA].live && both.fxCompressor[slotB].live &&
          std::abs(both.fxCompressor[slotB].gain - 0.5f) < 1e-6f,
          "input reset clears only its own route reading");
    for (int i = 0; i < 2; ++i) splitTick();
    split->replacePort(0, true);
    both = split->readMeters();
    check(!both.fxCompressor[slotA].live && both.fxCompressor[slotB].live &&
          std::abs(both.fxCompressor[slotB].gain - 0.5f) < 1e-6f,
          "output reset clears only its own route reading");
    for (int i = 0; i < 2; ++i) splitTick();
    split->disconnectOutput(0);
    both = split->readMeters();
    check(!both.fxCompressor[slotA].live && both.fxCompressor[slotB].live &&
          std::abs(both.fxCompressor[slotB].gain - 0.5f) < 1e-6f,
          "disconnected output clears only its own route reading");
    for (int i = 0; i < 2; ++i) splitTick();
    split->finishInput(0);
    both = split->readMeters();
    check(!both.fxCompressor[slotA].live && both.fxCompressor[slotB].live &&
          std::abs(both.fxCompressor[slotB].gain - 0.5f) < 1e-6f,
          "finished input clears only its own route reading");
}

} // namespace
int main() {
    static_assert(std::is_trivially_copyable_v<Matrix> && sizeof(Matrix) <= 4096);
    bounds();
    processors();
    dynamics();
    histories();
    spatialInserts();
    spatialResets();
    sharedSource();
    siblingHistory();
    reorderFullPlan();
    routing();
    privacy();
    phaserWetBoundary();
    phaserEngineBypass();
    historyWetEngineBypass();
    historyWetContinuity();
    dynamicsStateIsolation();
    neutralVoiceColor();
    malformedRackBounds();
    compressorReadings();
    std::cout << "Bounded stereo racks, topology, sample accuracy, privacy resets and limiting passed. Matrix "
              << sizeof(Matrix) << " bytes.\n";
}
