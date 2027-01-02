// SPDX-License-Identifier: AGPL-3.0-only
// Native denoise fixed-window probe. Compile directly with g++:
//   g++ -std=c++20 -Iapps/native tests/desktop/native_denoise_window_tests.cpp
//       apps/native/audio/effects.cpp -o native_denoise_window_tests
#include "audio/effects.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>
#include <numbers>
#include <vector>

using namespace fw;

namespace {
constexpr unsigned blockSize = rate / 100; // 480 frames, matching mixer period.

void check(bool pass, const char* what) {
    if (!pass) {
        std::cerr << "FAIL: " << what << '\n';
        std::exit(1);
    }
}

struct Window {
    const char* name;
    std::vector<Frame> in;
    std::vector<Frame> out;
};

// Deterministic low-amplitude stereo noise, no allocation in the DSP path.
Frame noiseSample(std::uint32_t& seed, float amplitude) {
    seed = seed * 1664525u + 1013904223u;
    const float a = static_cast<float>(static_cast<std::int32_t>(seed)) / 2147483648.f;
    seed = seed * 1664525u + 1013904223u;
    const float b = static_cast<float>(static_cast<std::int32_t>(seed)) / 2147483648.f;
    return {a * amplitude, b * amplitude};
}

// Speech-like pulse: voiced harmonics plus an envelope over one short burst.
Frame speechSample(unsigned index, unsigned total, double phase) {
    const double t = static_cast<double>(index) / rate;
    const double envelope = std::sin(std::numbers::pi * static_cast<double>(index) / total);
    const double value = 0.08 * envelope *
        (0.55 * std::sin(2 * std::numbers::pi * 140 * t) +
         0.30 * std::sin(2 * std::numbers::pi * 280 * t + 0.4) +
         0.15 * std::sin(2 * std::numbers::pi * 560 * t + phase));
    return {static_cast<float>(value), static_cast<float>(value * 0.7)};
}

void process(Window& w, fx::Engine& engine, fx::Rack rack) {
    w.out = w.in;
    for (std::size_t i = 0; i < w.out.size(); i += blockSize) {
        const auto count = std::min<std::size_t>(blockSize, w.out.size() - i);
        engine.process(rack, std::span<Frame>(w.out.data() + i, count));
    }
}

void report(const Window& w) {
    double inEnergy = 0, outEnergy = 0;
    bool finite = true;
    for (std::size_t i = 0; i < w.in.size(); ++i) {
        const Frame a = w.in[i], b = w.out[i];
        finite = finite && std::isfinite(a.l) && std::isfinite(a.r) &&
                 std::isfinite(b.l) && std::isfinite(b.r);
        inEnergy += static_cast<double>(a.l) * a.l + static_cast<double>(a.r) * a.r;
        outEnergy += static_cast<double>(b.l) * b.l + static_cast<double>(b.r) * b.r;
    }
    const double ratio = inEnergy > 0 ? outEnergy / inEnergy : 0;
    std::cout << std::left << std::setw(12) << w.name
              << " frames=" << w.in.size()
              << " finite=" << (finite ? "yes" : "no")
              << " inEnergy=" << std::setprecision(9) << inEnergy
              << " outEnergy=" << outEnergy
              << " energyRatio=" << ratio << '\n';
    check(finite, "window output finite");
    check(inEnergy > 0, "window has input energy");
    check(std::isfinite(ratio), "window energy ratio finite");
}

void denoiseWindows() {
    auto engine = std::make_unique<fx::Engine>();
    fx::Draft draft;
    check(draft.append(L"denoise", 0, 0, std::array<double, 2>{-40, 20}), "valid denoise graph");
    fx::Plan plan;
    check(plan.attach(0, 0, draft), "attach denoise rack");
    const auto rack = plan.rack(0, 0);

    // Existing dynamics fixture uses clear before each run and block.path with
    // engine.process(rack, block). Keep the same real usage below.
    engine->clear(rack);

    std::uint32_t seed = 0x12345678u;
    Window learn{"learn", {}, {}};
    for (unsigned i = 0; i < 10 * rate / 20; ++i) // 500 ms, ten 50 ms windows
        learn.in.push_back(noiseSample(seed, 0.001f));
    process(learn, *engine, rack);
    report(learn);

    Window pulse{"pulse", {}, {}};
    constexpr unsigned pulseFrames = rate / 10; // 100 ms strong speech-like burst
    for (unsigned i = 0; i < pulseFrames; ++i)
        pulse.in.push_back(speechSample(i, pulseFrames, 0.9));
    process(pulse, *engine, rack);
    report(pulse);

    Window tail{"tail", {}, {}};
    constexpr unsigned tailFrames = rate / 10; // 100 ms decay after the burst
    for (unsigned i = 0; i < tailFrames; ++i) {
        const float decay = 0.02f * (1.f - static_cast<float>(i) / tailFrames);
        const float sweep = std::sin(2 * std::numbers::pi * 220.f * i / rate);
        tail.in.push_back({decay * sweep, decay * sweep * 0.7f});
    }
    process(tail, *engine, rack);
    report(tail);

    Window post{"post", {}, {}};
    for (unsigned i = 0; i < rate / 5; ++i) // 200 ms settled low noise
        post.in.push_back(noiseSample(seed, 0.001f));
    process(post, *engine, rack);
    report(post);

    // Real algorithm contract: after learning a quiet floor, steady low-level
    // noise is suppressed, while a stronger speech-like pulse is retained.
    const auto energyRatio = [](const Window& w) {
        double inEnergy = 0, outEnergy = 0;
        for (std::size_t i = 0; i < w.in.size(); ++i) {
            const Frame a = w.in[i], b = w.out[i];
            inEnergy += static_cast<double>(a.l) * a.l + static_cast<double>(a.r) * a.r;
            outEnergy += static_cast<double>(b.l) * b.l + static_cast<double>(b.r) * b.r;
        }
        return outEnergy / inEnergy;
    };
    const double learnRatio = energyRatio(learn);
    const double pulseRatio = energyRatio(pulse);
    const double tailRatio = energyRatio(tail);
    const double postRatio = energyRatio(post);
    check(learnRatio > 0.02, "learning window bounded above noise floor");
    check(pulseRatio > 0.8, "stronger pulse preserved");
    check(postRatio < 0.35, "low noise suppressed after learning");
    check(postRatio < pulseRatio * 0.5, "post-noise energy below pulse energy ratio");
    check(tailRatio > 0 && tailRatio < 1.5, "tail bounded and nonzero");

    // Existing dynamics fixture clear check: clear learned floor.
    engine->clear(rack);
    double last = 0;
    for (unsigned p = 0; p < 40; ++p) {
        std::array<Frame, blockSize> block;
        block.fill({0.003f, 0});
        engine->process(rack, block);
        last = block.back().l;
    }
    std::cout << "clear_reset frames=" << 40 * blockSize
              << " output=" << last << " finite=" << (std::isfinite(last) ? "yes" : "no") << '\n';
    check(std::isfinite(last), "clear reset output finite");
    check(last < 0.0004f, "clear learned floor reset");
}
} // namespace

int main() {
    denoiseWindows();
    std::cout << "native denoise windows: ok\n";
    return 0;
}
