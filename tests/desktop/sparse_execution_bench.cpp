// SPDX-License-Identifier: AGPL-3.0-only
//
// Lightweight, repeatable cost measurement for the device-free sparse
// execution core (Executor). This is NOT a production real-time test:
// it measures wall time of install() and process() on synthetic data
// with no devices, no network and no recording, and it makes no
// real-time or throughput guarantee. Timings are reported as median
// and range on the machine that runs it, under the conditions printed
// at the top of the output; re-run on the target machine for a
// meaningful comparison. The production 8x8 matrix is untouched.
//
// Reproduce (not built by default; no CTest entry):
//   cmake -S apps/native -B .private/portable-release -DCMAKE_BUILD_TYPE=Release
//   cmake --build .private/portable-release --target fw_sparse_execution_bench
//   .private/portable-release/fw_sparse_execution_bench
//
// Per tier (16/32/64/128): full roster, maximum legal edges (first 8
// inputs to every output, fan-in 8), 480-frame blocks at an assumed
// 48 kHz, fixed-seed synthetic inputs. 3 warmup + 8 measured
// iterations in a single process. Install and process are timed
// separately, and the timed region contains only the Executor call
// itself: success, finiteness and checksum verification run after
// the stopwatch on every iteration, so reported times are the kernel
// calls, not kernel-plus-verification composites. A dense reference (same environment, untimed) is
// compared once per tier; mute/stop control and alias/finite
// rejection are verified (and the rejections timed) as well.
#include "audio/sparse_execution.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#ifndef FW_BENCH_BUILD_TYPE
#define FW_BENCH_BUILD_TYPE "unspecified"
#endif

namespace {

using namespace fw;
using namespace fw::sparse_exec;

constexpr std::size_t kBlockFrames = 480; // 10 ms at an assumed 48 kHz.
constexpr int kWarmup = 3;
constexpr int kMeasured = 8;
constexpr std::uint64_t kSeed = 20270102ULL; // Fixed: same inputs every run.

void fail(const char* message) {
    std::cerr << "Bench failed: " << message << '\n';
    std::exit(1);
}

void check(bool ok, const char* message) {
    if (!ok) fail(message);
}

SparseState mustOk(const AdmissionOutcome& outcome, const char* message) {
    check(outcome.ok, message);
    return outcome.state;
}

std::uint32_t addOk(SparseState& state, ChannelKind kind) {
    AdmissionOutcome outcome = addChannel(state, kind);
    state = mustOk(outcome, "addChannel succeeds");
    return state.channels().back().id;
}

struct Fixture {
    SparseState state;
    std::vector<std::uint32_t> inputIds;
    std::vector<std::uint32_t> outputIds;
};

// Full roster, maximum legal edges: first 8 inputs to every output,
// varied gains in [-12, -1] dB so no two edges share a coefficient.
Fixture maxEdgeFixture(int tier) {
    Fixture fixture;
    fixture.state = mustOk(createRouter(tier), "createRouter");
    for (int i = 0; i < tier; ++i) fixture.inputIds.push_back(addOk(fixture.state, ChannelKind::Input));
    for (int j = 0; j < tier; ++j) fixture.outputIds.push_back(addOk(fixture.state, ChannelKind::Output));
    std::vector<SendRequest> requests;
    for (const std::uint32_t to : fixture.outputIds)
        for (std::size_t i = 0; i < 8; ++i)
            requests.push_back(SendRequest{fixture.inputIds[i], to, -12.0 + 2.0 * static_cast<double>(i % 7)});
    fixture.state = mustOk(connectBatch(fixture.state, requests), "max-edge fill admitted");
    fixture.state = mustOk(start(fixture.state), "start");
    return fixture;
}

// Deterministic splitmix64: fixed-seed inputs in [-0.5, 0.5).
std::vector<Frame> syntheticBlock(std::uint32_t channel, std::size_t frames) {
    std::uint64_t state = kSeed + 0x9e3779b97f4a7c15ULL * (static_cast<std::uint64_t>(channel) + 1);
    std::vector<Frame> block(frames);
    for (Frame& frame : block) {
        auto next = [&state] {
            state += 0x9e3779b97f4a7c15ULL;
            std::uint64_t z = state;
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
            return z ^ (z >> 31);
        };
        frame.l = static_cast<float>(static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0) - 0.5);
        frame.r = static_cast<float>(static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0) - 0.5);
    }
    return block;
}

struct Blocks {
    std::vector<std::unique_ptr<std::vector<Frame>>> inputStorage;
    std::vector<std::unique_ptr<std::vector<Frame>>> outputStorage;
    std::vector<ConstChannelBlock> inputs;
    std::vector<ChannelBlock> outputs;
};

Blocks makeBlocks(const Fixture& fixture) {
    Blocks blocks;
    for (std::size_t i = 0; i < fixture.inputIds.size(); ++i) {
        blocks.inputStorage.push_back(
            std::make_unique<std::vector<Frame>>(syntheticBlock(static_cast<std::uint32_t>(i), kBlockFrames)));
        blocks.inputs.push_back(ConstChannelBlock{fixture.inputIds[i], *blocks.inputStorage.back()});
    }
    for (std::size_t j = 0; j < fixture.outputIds.size(); ++j) {
        blocks.outputStorage.push_back(std::make_unique<std::vector<Frame>>(kBlockFrames, Frame{7.0f, -7.0f}));
        blocks.outputs.push_back(ChannelBlock{fixture.outputIds[j], *blocks.outputStorage.back()});
    }
    return blocks;
}

double checksum(const Blocks& blocks) {
    double sum = 0.0;
    for (const auto& storage : blocks.outputStorage)
        for (const Frame& frame : *storage) sum += static_cast<double>(frame.l) + static_cast<double>(frame.r);
    return sum;
}

bool allFinite(const Blocks& blocks) {
    for (const auto& storage : blocks.outputStorage)
        for (const Frame& frame : *storage)
            if (!std::isfinite(frame.l) || !std::isfinite(frame.r)) return false;
    return true;
}

// Dense reference, straight from SparseState + levels(); untimed,
// used once per tier to verify the sparse synthesis in this process.
std::vector<std::vector<Frame>> denseReference(const SparseState& state,
                                               const std::vector<std::vector<Frame>>& inputs,
                                               const std::vector<std::uint32_t>& inputIds,
                                               const std::vector<std::uint32_t>& outputIds) {
    std::vector<std::vector<Frame>> outputs(outputIds.size());
    for (auto& out : outputs) out.assign(kBlockFrames, Frame{});
    for (const GateLevel& level : levels(state)) {
        if (!level.open) continue;
        std::size_t i = 0, j = 0;
        for (std::size_t k = 0; k < inputIds.size(); ++k)
            if (inputIds[k] == level.from) i = k;
        for (std::size_t k = 0; k < outputIds.size(); ++k)
            if (outputIds[k] == level.to) j = k;
        double gainDb = 0.0;
        for (const Edge& edge : state.edges())
            if (edge.from == level.from && edge.to == level.to) gainDb = edge.gain;
        const Frame gain{static_cast<float>(std::pow(10.0, gainDb / 20.0)),
                         static_cast<float>(std::pow(10.0, gainDb / 20.0))};
        for (std::size_t f = 0; f < kBlockFrames; ++f) outputs[j][f].add(inputs[i][f], gain);
    }
    return outputs;
}

template <typename Timed, typename Verify>
std::vector<double> timeIterations(int warmup, int measured, Timed&& timed, Verify&& verify) {
    std::vector<double> samples;
    samples.reserve(static_cast<std::size_t>(measured));
    for (int iteration = 0; iteration < warmup + measured; ++iteration) {
        const auto begin = std::chrono::steady_clock::now();
        timed(); // Timed region: the Executor call only.
        const auto end = std::chrono::steady_clock::now();
        if (iteration >= warmup)
            samples.push_back(std::chrono::duration<double, std::nano>(end - begin).count());
        verify(); // After the stopwatch, on every iteration.
    }
    return samples;
}

struct Stats {
    double median = 0, min = 0, max = 0;
};

Stats summarise(std::vector<double> samples) {
    check(!samples.empty(), "timing run produced samples");
    std::sort(samples.begin(), samples.end());
    Stats stats;
    stats.min = samples.front();
    stats.max = samples.back();
    const std::size_t mid = samples.size() / 2;
    stats.median = samples.size() % 2 ? samples[mid] : 0.5 * (samples[mid - 1] + samples[mid]);
    return stats;
}

void printStats(const char* label, const Stats& stats, const char* unit) {
    std::cout << "  " << label << ": median " << stats.median << ' ' << unit
              << "  (range " << stats.min << " .. " << stats.max << ' ' << unit << ")\n";
}

void runTier(int tier) {
    Fixture fixture = maxEdgeFixture(tier);
    check(fixture.state.edgeCount() == static_cast<std::size_t>(tier) * 8, "fixture at max legal edges");
    Executor executor;
    check(executor.install(fixture.state).has_value(), "initial install succeeds");

    // Actual storage sizes, measured from the live objects.
    const std::size_t inputBufferBytes =
        fixture.inputIds.size() * kBlockFrames * sizeof(Frame);
    const std::size_t outputBufferBytes =
        fixture.outputIds.size() * kBlockFrames * sizeof(Frame);
    std::cout << "tier " << tier << ": edges " << fixture.state.edgeCount()
              << " (fan-in 8/output), edge-frames " << fixture.state.edgeCount() * kBlockFrames
              << ", Executor sizeof " << sizeof(Executor) << " bytes, Ticket sizeof "
              << sizeof(Executor::Ticket) << " bytes, input buffers " << inputBufferBytes
              << " bytes, output buffers " << outputBufferBytes << " bytes\n";

    // Install wall time: warmup + measured, same Executor, same state.
    // The success check runs after the stopwatch (see timeIterations).
    std::optional<Executor::Ticket> installResult;
    const Stats installStats = summarise(
        timeIterations(kWarmup, kMeasured,
                       [&] { installResult = executor.install(fixture.state); },
                       [&] { check(installResult.has_value(), "timed install succeeds"); }));
    printStats("install", installStats, "ns");

    // Process wall time under the current ticket. Inputs are reused
    // (process never writes inputs); outputs are re-zeroed by process.
    const Executor::Ticket ticket = executor.currentTicket();
    Blocks blocks = makeBlocks(fixture);
    double referenceChecksum = 0.0;
    bool haveReferenceChecksum = false;
    bool processOk = false;
    const Stats processStats = summarise(
        timeIterations(kWarmup, kMeasured,
                       [&] { processOk = executor.process(ticket, blocks.inputs, blocks.outputs); },
                       [&] {
                           check(processOk, "timed process succeeds");
                           check(allFinite(blocks), "timed process stays finite");
                           const double sum = checksum(blocks);
                           if (!haveReferenceChecksum) {
                               referenceChecksum = sum;
                               haveReferenceChecksum = true;
                           }
                           check(sum == referenceChecksum,
                                 "process checksum stable across iterations");
                       }));
    printStats("process", processStats, "ns");
    // Descriptive ratio only -- not a throughput or real-time claim.
    std::cout << "  process descriptive ratio: " << processStats.median /
                  static_cast<double>(fixture.state.edgeCount() * kBlockFrames)
              << " ns/edge-frame (descriptive only, not a throughput claim)\n";

    // Dense-reference verification, untimed, one block.
    {
        check(executor.process(ticket, blocks.inputs, blocks.outputs), "dense-check process succeeds");
        std::vector<std::vector<Frame>> inputs;
        for (const auto& storage : blocks.inputStorage) inputs.push_back(*storage);
        const auto expected = denseReference(fixture.state, inputs, fixture.inputIds, fixture.outputIds);
        for (std::size_t j = 0; j < expected.size(); ++j)
            for (std::size_t f = 0; f < kBlockFrames; ++f)
                check((*blocks.outputStorage[j])[f].l == expected[j][f].l &&
                          (*blocks.outputStorage[j])[f].r == expected[j][f].r,
                      "bench output matches dense reference");
        std::cout << "  dense reference: matched bit-for-bit (1 untimed block)\n";
    }

    // Control verification: stop installs a zero-edge plan and
    // silences; muting one input drops exactly its sends. Untimed.
    {
        const SparseState stopped = mustOk(stop(fixture.state), "stop fixture");
        const auto stoppedTicket = executor.install(stopped);
        check(stoppedTicket.has_value() && executor.edgeCount() == 0, "stop install compiles no edges");
        check(executor.process(*stoppedTicket, blocks.inputs, blocks.outputs), "stopped process succeeds");
        for (const auto& storage : blocks.outputStorage)
            for (const Frame& frame : *storage)
                check(frame.l == 0.0f && frame.r == 0.0f, "stop is silent");
        const SparseState muted = mustOk(setMuted(fixture.state, fixture.inputIds[0], true), "mute fixture");
        const auto mutedTicket = executor.install(muted);
        check(mutedTicket.has_value() && executor.edgeCount() == fixture.state.edgeCount() - tier,
              "input mute drops exactly its sends");
        std::cout << "  control: stop silent, input mute drops " << tier << " sends (untimed)\n";
        check(executor.install(fixture.state).has_value(), "reinstall running plan");
    }

    // Precheck rejections: aliasing and non-finite input. Each must
    // fail and leave every output byte-identical; rejection wall
    // time is reported as its own measured quantity.
    const Executor::Ticket current = executor.currentTicket();
    {
        Blocks aliased = makeBlocks(fixture);
        aliased.outputs[0].frames = std::span<Frame>(aliased.inputStorage[0]->data(), kBlockFrames);
        std::vector<std::vector<Frame>> before;
        for (const ChannelBlock& block : aliased.outputs)
            before.emplace_back(block.frames.begin(), block.frames.end());
        bool aliasRejected = false;
        const Stats aliasStats = summarise(
            timeIterations(kWarmup, kMeasured,
                           [&] { aliasRejected = !executor.process(current, aliased.inputs, aliased.outputs); },
                           [&] { check(aliasRejected, "alias rejected"); }));
        for (std::size_t j = 0; j < before.size(); ++j) {
            check(aliased.outputs[j].frames.size() == before[j].size(), "alias keeps frame count");
            check(std::memcmp(aliased.outputs[j].frames.data(), before[j].data(),
                              before[j].size() * sizeof(Frame)) == 0,
                  "alias rejection leaves outputs byte-identical");
        }
        printStats("alias rejection", aliasStats, "ns");
    }
    {
        Blocks bad = makeBlocks(fixture);
        (*bad.inputStorage[0])[7].l = std::numeric_limits<float>::quiet_NaN();
        bool finiteRejected = false;
        const Stats finiteStats = summarise(
            timeIterations(kWarmup, kMeasured,
                           [&] { finiteRejected = !executor.process(current, bad.inputs, bad.outputs); },
                           [&] { check(finiteRejected, "NaN rejected"); }));
        printStats("non-finite rejection", finiteStats, "ns");
    }
    std::cout << "  prechecks: alias and non-finite rejections verified\n";
}

} // namespace

int main() {
    std::cout << "Sparse execution cost measurement (device-free, synthetic only)\n"
              << "  compiler: " << __VERSION__ << ", C++" << __cplusplus
              << ", build type: " << FW_BENCH_BUILD_TYPE << ", pointer: " << sizeof(void*) * 8 << " bits\n"
              << "  assumed sample rate 48000 Hz, block " << kBlockFrames
              << " frames (10 ms), fixed seed " << kSeed << ", warmup " << kWarmup
              << " + measured " << kMeasured << " iterations, single process\n"
              << "  no devices, no network, no recording; production 8x8 unchanged\n"
              << "  wall times are observations on this machine only -- no real-time\n"
              << "  or throughput guarantee is claimed\n";
    for (const int tier : {16, 32, 64, 128}) runTier(tier);
    std::cout << "Sparse execution bench passed\n";
    return 0;
}
