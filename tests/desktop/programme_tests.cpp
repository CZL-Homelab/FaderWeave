// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/mixer.hpp"
#include "audio/programme.hpp"
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <string_view>

using namespace fw;

namespace {
using Block = std::array<Frame, period>;
static_assert(sizeof(ProgrammeMeter) < 132 * 1024);

void check(bool ok, const char* why) {
    if (!ok) {
        std::cerr << "Failed: " << why << '\n';
        std::exit(1);
    }
}

void near(std::optional<double> value, double reference, double tolerance, const char* label) {
    if (value) std::cout << label << " " << *value << " (ref " << reference << ")\n";
    check(value && std::abs(*value - reference) < tolerance, label);
}

Block sine(unsigned hz, double gain, double phase = 0) {
    Block block;
    for (unsigned i = 0; i < period; ++i) {
        const auto x = float(gain * std::sin(phase + 2 * std::numbers::pi * hz * i / rate));
        block[i] = {x,x};
    }
    return block;
}

void windows() {
    auto meter = std::make_unique<ProgrammeMeter>(7);
    const auto tone = sine(1000, 0.1);
    const auto& r = meter->reading();
    // Cross a 32-bit frame boundary. Split each block at an odd sample.
    std::uint64_t offset = (1ULL << 32) - 123;
    const auto feed = [&](const Block& block, int count) {
        while (count-- > 0) {
            meter->consume(std::span(block).first(17), offset);
            meter->consume(std::span(block).subspan(17), offset + 17);
            offset += block.size();
        }
    };
    feed(tone,39);
    check(!r.momentary && !r.integrated && !r.shortTerm && r.epoch == 7, "400 ms warmup");
    feed(tone,1);
    near(r.momentary, -20, .05, "400 ms M");
    near(r.integrated, -20, .05, "400 ms I");
    feed(tone,259);
    check(!r.shortTerm, "3 s warmup");
    feed(tone,1);
    near(r.shortTerm, -20, .05, "3 s S");
    near(r.sample, -20, .001, "sample peak");
    near(r.truePeak, -20, .03, "1 kHz TP");
    feed(sine(1000, 0.001),300);
    near(r.momentary, -60, .05, "low M");
    // At exactly 3 seconds the window still includes the filter transition.
    near(r.shortTerm, -59.7, .05, "level step S");
    near(r.integrated, -20.2, .09, "relative gate I");
    feed(sine(1000, 0.001),10);
    near(r.shortTerm, -60, .05, "settled S");
    feed({},310);
    check(!r.momentary && !r.shortTerm && r.integrated && r.sample, "silent windows, held history");
    meter->consume(tone,offset + 1);
    meter->consume(tone,offset + period + 1);
    check(r.incomplete && !r.sample && !r.integrated && !r.truePeak && r.epoch == 7, "gap invalidates epoch");
}

void lowAndIntersample() {
    auto meter = std::make_unique<ProgrammeMeter>(1);
    auto quiet = sine(1000, .00001);
    for (unsigned i = 0; i < 50; ++i) meter->consume(quiet,i*period);
    near(meter->reading().momentary, -100, .05, "below absolute gate");
    check(!meter->reading().integrated, "absolute gate");
    meter = std::make_unique<ProgrammeMeter>(2);
    auto tone = sine(12000, 1.1, std::numbers::pi / 4);
    for (unsigned i = 0; i < 50; ++i) {
        auto block = tone;
        if (!i) for (unsigned k = 0; k < period; ++k)
            block[k].l = block[k].r = tone[k].l * float(k) / period;
        meter->consume(block,i*period);
    }
    const auto& r = meter->reading();
    near(r.sample, 20 * std::log10(1.1 / std::sqrt(2.)), .001, "12 kHz sample peak");
    near(r.truePeak, 20 * std::log10(1.1), .02, "12 kHz TP above zero");
    near(r.momentary, 4.2, .055, "12 kHz M");
    near(r.integrated, 4.1, .055, "12 kHz I");
    tone[0].r = std::numeric_limits<float>::infinity();
    meter->consume(tone,50*period);
    check(r.incomplete && !r.integrated, "invalid input");
}

Matrix rehearsal() {
    Matrix mix;
    mix.inputs = 5;
    mix.outputs = 4;
    for (unsigned i = 0; i < mix.inputs; ++i)
        for (unsigned j = 0; j < mix.outputs; ++j)
            if ((!j || i != 3) && !(j == 2 && i == 1) && !(j == 3 && i == 2))
                mix.sends[i][j] = {.25f,.25f};
    return mix;
}

void isolation() {
    for (unsigned tap = 0; tap < 4; ++tap) {
        auto a = std::make_unique<Mixer>(), b = std::make_unique<Mixer>();
        Probe plain, watched;
        Block x{}, y{};
        auto mix = rehearsal();
        auto meter = std::make_unique<ProgrammeMeter>(1);
        for (unsigned i = 0; i < 250; ++i) {
            if (i == 80) for (auto& sends : mix.sends) sends[1] = {};
            if (i == 160) mix = rehearsal();
            if (!i || i == 80 || i == 160) { a->apply(mix); b->apply(mix); }
            if (i == 90) meter = std::make_unique<ProgrammeMeter>(2);
            plain.tick(*a,5,4,tap,x);
            watched.tick(*b,5,4,tap,y, i >= 20 && i < 230 ? meter.get() : nullptr);
            check(!std::memcmp(x.data(),y.data(),sizeof(x)), "meter changed bus audio");
            if (i == 79 || i == 229) check(meter->reading().integrated.has_value(), "programme signal");
            if (i == 159) {
                const auto& r = meter->reading();
                check(r.ticks == 7 && !r.integrated && !r.truePeak && !r.sample && !r.incomplete,
                      "A2 muted after reset while other buses are live");
            }
        }
        check(meter->reading().ticks == 14, "disabled meter stopped");
    }
}

void duration(unsigned seconds) {
    auto meter = std::make_unique<ProgrammeMeter>(1);
    const auto tone = sine(1000,0.1);
    for (unsigned i = 0; i < seconds * 100; ++i) meter->consume(tone, std::uint64_t(i) * period);
    check(meter->reading().ticks == seconds * 10 && !meter->reading().incomplete, "elapsed audio time");
    std::cout << seconds << " s ";
    near(meter->reading().integrated,-20,.05,"I");
    std::cout << "Fixed meter bytes " << sizeof(ProgrammeMeter) << '\n';
}
} // namespace

int main(int argc, char** argv) {
    windows();
    lowAndIntersample();
    isolation();
    duration(argc == 2 && std::string_view(argv[1]) == "--extended" ? 600 : 60);
}
