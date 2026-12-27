// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/mixer.hpp"
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <string_view>

using namespace fw;

namespace {
using Block = std::array<Frame, period>;

void check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << "Failed: " << message << '\n';
        std::exit(1);
    }
}
bool near(float a, float b) { return std::abs(a - b) < 1e-5f; }

void signalPaths() {
    auto mixer = std::make_unique<Mixer>();
    Matrix s;
    s.inputs = 2;
    s.outputs = 2;
    s.sends[0][0] = {1, 0.5f};
    s.sends[1][0] = {0.5f, 0.25f};
    s.sends[1][1] = {0, 1};
    mixer->apply(s);
    Block voice, playback, headphones, call;
    voice.fill({0.2f, 0.1f});
    playback.fill({0.3f, -0.2f});
    const auto tick = [&] {
        mixer->capture(0, voice);
        mixer->capture(1, playback);
        mixer->render(0, headphones);
        mixer->render(1, call);
    };
    tick();
    check(headphones.back().l == 0, "silent pre-roll");
    tick();
    tick();
    check(headphones.front().l < 0.005f && headphones.front().l > 0, "opening slew");
    tick();
    for (auto frame : headphones) check(near(frame.l, 0.35f) && near(frame.r, 0), "send sum and pan");
    for (auto frame : call) check(near(frame.l, 0) && near(frame.r, -0.2f), "independent bus");
    auto peaks = mixer->readMeters();
    check(near(peaks.inputs[0].l, 0.2f) && near(peaks.outputs[1].r, 0.2f), "stereo peak");
    check(mixer->readMeters().inputs[0].l == 0, "meter reset");
    s.sends[0][0] = {};
    mixer->apply(s);
    tick();
    for (auto frame : headphones) check(near(frame.l, 0.15f), "mute takes effect at next block");
    voice.fill({0.7f, 0.7f});
    for (int i = 0; i < 100; ++i) tick();
    s.sends[0][0] = {1,1};
    mixer->apply(s);
    voice.fill({});
    for (int i = 0; i < 6; ++i) {
        tick();
        for (auto frame : headphones) check(near(frame.l, 0.15f), "no buffered speech after unmute");
    }
    s.sends[1][1] = {};
    mixer->apply(s);
    tick();
    for (auto frame : call) check(frame.l == 0 && frame.r == 0, "bus mute");
    auto closed = s;
    closed.sends[1][0] = {};
    auto combined = s;
    combined.replace(closed);
    combined.replace(s);
    mixer->apply(combined);
    playback.fill({});
    tick();
    for (auto frame : headphones) check(frame.l == 0, "fast mute/unmute drops queued samples");
    playback.fill({0.3f, -0.2f});
    for (int i = 0; i < 5; ++i) tick();
    check(near(headphones.back().l,0.15f), "new samples resume");
    mixer->discontinuity(1);
    tick();
    check(headphones.back().l == 0, "reset after discontinuity");
}

void protection() {
    auto mixer = std::make_unique<Mixer>();
    Matrix matrix;
    matrix.inputs = maxInputs;
    matrix.outputs = maxOutputs;
    for (auto& input : matrix.sends) input.fill({63.1f, 63.1f});
    mixer->apply(matrix);
    Block source, result;
    source.fill({1, -0.5f});
    for (int n = 0; n < 8; ++n) {
        for (unsigned i = 0; i < maxInputs; ++i) mixer->capture(i, source);
        for (unsigned i = 0; i < maxOutputs; ++i) {
            mixer->render(i, result);
            for (auto s : result) {
                check(std::abs(s.l) <= 0.89126f && near(s.r, -0.5f * s.l), "linked limiter");
            }
        }
    }
    const auto meters = mixer->readMeters();
    for (unsigned i = 0; i < maxOutputs; ++i) check(meters.limited[i], "overload meter");

    Channel strip;
    auto sanitized = strip.process({std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()});
    check(sanitized.l == 0 && sanitized.r == 0, "malformed samples");
    strip.configure({true, false, false});
    for (unsigned i = 0; i < rate; ++i) strip.process({0.4f, 0.4f});
    check(near(strip.process({0.4f, 0.4f}).l, 0), "DC rejection");
    strip.configure({false, true, false});
    for (unsigned i = 0; i < rate; ++i) strip.process({0.001f, 0.001f});
    check(strip.process({0.001f, 0.001f}).l == 0, "noise gate");
    for (unsigned i = 0; i < period * 4; ++i) strip.process({0.3f, 0.3f});
    check(near(strip.process({0.3f, 0.3f}).l, 0.3f), "gate opens");
    strip.configure({false, false, true});
    for (unsigned i = 0; i < rate; ++i) strip.process({1, 0.5f});
    const auto compressed = strip.process({1, 0.5f});
    check(compressed.l > 0.24f && compressed.l < 0.26f && near(compressed.l, 2 * compressed.r), "compression");
}

void clocks(unsigned blocks) {
    Timeline line;
    Timeline::Cursor fast{}, slow{};
    Frame a{}, b{};
    Block samples;
    unsigned resyncs = 0;
    // Two independent sinks each offset by 200 ppm in opposite directions.
    for (unsigned n = 0; n < blocks; ++n) {
        for (unsigned k = 0; k < period; ++k) line.put({0.1f,-0.1f});
        samples.fill({});
        line.read(fast, samples, a, {1,1}, resyncs);
        if (n % 5000 == 4999) line.read(fast, samples, a, {1,1}, resyncs);
        if (n % 5000 != 4999) line.read(slow, samples, b, {1,1}, resyncs);
    }
    check(resyncs == 0 && slow.primed && fast.primed, "drift within buffer budget");
    check(line.end() == std::uint64_t(blocks) * period, "frame counter overflow");
    std::cout << line.end() << " simulated frames per input. Fast and slow sinks, zero drift resyncs.\n";
    for (unsigned n = 0; n < Timeline::capacity + period; ++n) line.put({0.22f, 0.11f});
    samples.fill({});
    line.read(slow, samples, b, {1,1}, resyncs);
    check(resyncs == 1 && near(samples.back().l, 0.22f), "jump to fresh frames after stall");
    for (int i = 0; i < 6; ++i) line.read(slow, samples, b, {1,1}, resyncs);
    check(!slow.primed && b.l == 0, "no replay on underflow");
}
} // namespace

int main(int argc, char** argv) {
    signalPaths();
    protection();
    // The optional accelerated run passes the 32-bit sample counter boundary.
    clocks(argc == 2 && std::string_view(argv[1]) == "--extended" ? 26 * 3600 * 100 : 30000);
    std::cout << "Mixer passed. Stereo paths, mute flush, 8 x 4, filters, limiter and clock drift.\n";
}
