// SPDX-License-Identifier: AGPL-3.0-only
// Offline throughput only. No device clocks, microphone, network, files or GUI.
#include "audio/mixer.hpp"
#include <bit>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <memory>
#include <numeric>
#include <stdexcept>

using namespace fw;
namespace {
constexpr unsigned warmup = 100, blocks = 500;
using Block = std::array<Frame, period>;
enum class Preset { dry, studio, full, denoise };

Matrix patch(Preset preset) {
    Matrix matrix;
    matrix.inputs = maxInputs;
    matrix.outputs = maxOutputs;
    for (auto& row : matrix.sends) row.fill({0.2f, 0.2f});
    if (preset == Preset::dry) return matrix;
    const auto program = [&](unsigned input, unsigned output) {
        fx::Draft draft;
        unsigned slot = 0;
        auto append = [&](std::wstring_view kind, std::initializer_list<double> args) {
            if (!draft.append(kind, slot, 0, {args.begin(), args.size()})) throw std::runtime_error("Bad effect");
            ++slot;
        };
        if (preset == Preset::denoise) {
            for (int i = 0; i < 4; ++i) append(L"denoise", {-55, 12});
        } else if (input != fx::bus) {
            append(L"denoise", {-58, 15});
            append(L"gate", {-55, 3, 40, 150, -50});
            append(L"eq", {3800, 2, 1.2});
            append(L"deesser", {6500, -30, 8});
            append(L"compressor", {-24, 3, 5, 100, 2, 6});
        } else {
            append(L"lowshelf", {110, -2});
            switch (output % 4) {
            case 0: append(L"reverb", {65, 35, 20}); break;
            case 1: append(L"chorus", {0.8, 9, 15}); break;
            case 2: append(L"delay", {270, 50, 30}); break;
            case 3: append(L"flanger", {0.4, 4, 50, 25}); break;
            }
            append(L"limiter", {-2, 100});
        }
        if (!matrix.effects.attach(input, output, draft)) throw std::runtime_error("Bad rack");
    };
    for (unsigned j = 0; j < (preset == Preset::studio ? 1 : maxOutputs); ++j) {
        program(j, j);
        program(fx::bus, j);
    }
    return matrix;
}

void measure(const char* label, Preset preset) {
    using Clock = std::chrono::steady_clock;
    auto mixer = std::make_unique<Mixer>();
    mixer->apply(patch(preset));
    std::array<Block, maxInputs> signals;
    unsigned seed = 17;
    const auto noise = [&] {
        seed = 1664525u * seed + 1013904223u;
        return static_cast<float>(seed >> 16) / 65536.f - 0.5f;
    };
    for (auto& block : signals) for (auto& s : block) s = {noise(), noise()};
    std::array<double, blocks> times{};
    Block output;
    unsigned checksum = 0;
    for (unsigned n = 0; n < warmup + blocks; ++n) {
        const auto start = Clock::now();
        for (unsigned i = 0; i < maxInputs; ++i) mixer->capture(i, signals[(i + n) % maxInputs]);
        for (unsigned j = 0; j < maxOutputs; ++j) {
            mixer->render(j, output);
            const auto s = output[(37 * n + j) % period];
            checksum = checksum * 31u + std::bit_cast<unsigned>(s.l);
            checksum = checksum * 31u + std::bit_cast<unsigned>(s.r);
        }
        if (n >= warmup) times[n - warmup] = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
    }
    if (!checksum || mixer->readMeters().resyncs) throw std::runtime_error("Empty output or resync");
    std::sort(times.begin(), times.end());
    const double mean = std::accumulate(times.begin(), times.end(), 0.) / blocks;
    std::cout << label << " us/block mean " << mean << ", p50 " << times[blocks / 2]
              << ", p95 " << times[blocks * 95 / 100] << ", p99 " << times[blocks * 99 / 100]
              << ", checksum " << std::hex << checksum << std::dec << '\n';
}
} // namespace

int main() {
    std::cout << std::fixed << std::setprecision(2)
              << "Synthetic 48 kHz 8x8, all 64 sends open. " << warmup << " warmup + "
              << blocks << " timed blocks, 480 stereo frames per stream (10 ms).\n";
    measure("Dry", Preset::dry);
    measure("Voice + master (8 nodes, 1 history)", Preset::studio);
    measure("Full (64 nodes, 8 histories)", Preset::full);
    measure("Stress (64 three-band denoisers)", Preset::denoise);
}
