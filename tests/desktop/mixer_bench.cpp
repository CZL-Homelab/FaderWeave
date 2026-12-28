// SPDX-License-Identifier: AGPL-3.0-only
// Optional offline throughput check. No endpoints, WebView or device clocks.
#include "audio/mixer.hpp"
#include <bit>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>

using namespace fw;

namespace {
using Block = std::array<Frame, period>;
constexpr unsigned warmup = 64, blocks = 1000, repetitions = 7;
enum class Load { muted, sparse, full, effects, drift };
struct Result {
    double milliseconds;
    unsigned frames;
    std::uint32_t checksum;
};

Matrix routing(Load load) {
    Matrix mix;
    mix.inputs = maxInputs;
    mix.outputs = maxOutputs;
    for (unsigned i = 0; i < mix.inputs; ++i) {
        if (load == Load::effects) {
            mix.processing[i] = {true, true, true};
            mix.modes[i] = i % 2 ? BusMode::swap : BusMode::mono;
        }
        for (unsigned j = 0; j < mix.outputs; ++j) {
            if (load == Load::muted || (load == Load::sparse && i != j)) continue;
            mix.sends[i][j] = {0.10f + 0.01f * i, 0.15f - 0.01f * j};
        }
    }
    return mix;
}

Result measure(Load load) {
    auto mixer = std::make_unique<Mixer>();
    mixer->apply(routing(load));
    // Precompute synthetic stereo input. Rotate blocks to vary the signal
    // without timing waveform generation or any file I/O.
    std::array<Block, maxInputs> signal{};
    unsigned seed = 17;
    const auto sample = [&] {
        seed = 1664525u * seed + 1013904223u;
        return static_cast<float>(seed >> 16) / 65536.0f - 0.5f;
    };
    for (auto& block : signal) for (auto& frame : block) frame = {sample(), sample()};
    std::array<Frame, period + period / 5> output;

    unsigned frames = 0, resyncs = 0;
    std::uint32_t checksum = 0;
    const auto observe = [&](Frame value) {
        checksum = checksum * 31u + std::bit_cast<std::uint32_t>(value.l);
        checksum = checksum * 31u + std::bit_cast<std::uint32_t>(value.r);
    };
    const auto tick = [&](unsigned n) {
        for (unsigned i = 0; i < maxInputs; ++i) mixer->capture(i, signal[(n + i) % maxInputs]);
        for (unsigned j = 0; j < maxOutputs; ++j) {
            // Start offset by a fraction of a packet to exercise clock
            // correction immediately, then run at approximately +/-200 ppm.
            unsigned size = period;
            if (load == Load::drift) {
                const unsigned offset = n >= 4 && n < 8 ? period / 5 : unsigned(n % 10 == 0);
                size = j % 2 ? period - offset : period + offset;
            }
            auto span = std::span(output).first(size);
            mixer->render(j, span);
            frames += static_cast<unsigned>(span.size());
            // Consume every bus every tick without timing a full extra DSP pass.
            observe(span[(n * 37 + j) % span.size()]);
        }
        if (n % 4 == 3) {
            auto meters = mixer->readMeters();
            resyncs += meters.resyncs;
            for (auto peak : meters.inputs) observe(peak);
            for (auto peak : meters.outputs) observe(peak);
        }
    };
    for (unsigned n = 0; n < warmup; ++n) tick(n);
    frames = 0;
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    for (unsigned n = warmup; n < warmup + blocks; ++n) tick(n);
    const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start);
    if (resyncs) throw std::runtime_error("Unexpected resync");
    return {elapsed.count(), frames, checksum};
}

void report(const char* name, Load load) {
    std::array<double, repetitions> times{};
    std::uint32_t expected = 0;
    unsigned frames = 0;
    for (unsigned n = 0; n < repetitions; ++n) {
        const auto result = measure(load);
        if (n && result.checksum != expected) throw std::runtime_error("Unstable samples or meters");
        expected = result.checksum;
        frames = result.frames;
        times[n] = result.milliseconds;
    }
    std::cout << name << " ms:";
    for (auto time : times) std::cout << ' ' << time;
    std::sort(times.begin(), times.end());
    const double median = times[repetitions / 2];
    std::cout << " | median " << median * 1000 / blocks << " us/block, "
              << frames / (median * 1000) << " M output stereo frames/s, checksum "
              << std::hex << expected << std::dec << '\n';
}
} // namespace

int main() {
    std::cout << std::fixed << std::setprecision(2)
              << rate << " Hz, " << maxInputs << 'x' << maxOutputs << ", " << period
              << " frames/block, " << warmup << " warmup + " << blocks << " timed blocks/run\n";
    report("Muted", Load::muted);
    report("Sparse", Load::sparse);
    report("Full", Load::full);
    report("Full + DSP", Load::effects);
    report("Full + drift", Load::drift);
}
