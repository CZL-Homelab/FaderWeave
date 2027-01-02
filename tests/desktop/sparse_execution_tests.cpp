// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/sparse_execution.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace fw;
using namespace fw::sparse_exec;

void check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << "Failed: " << message << '\n';
        std::exit(1);
    }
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

void connectOk(SparseState& state, std::uint32_t from, std::uint32_t to, double gain = 0.0) {
    state = mustOk(connect(state, from, to, gain), "connect succeeds");
}

Executor::Ticket mustInstall(Executor& executor, const SparseState& state, const char* message) {
    std::optional<Executor::Ticket> ticket = executor.install(state);
    check(ticket.has_value(), message);
    check(executor.installed() && executor.currentTicket() == *ticket,
          "install returns the current ticket");
    return *ticket;
}

// Heap fixture: distinct synthetic source per input (no two share a
// waveform), so a wrong slot mapping cannot hide behind equal signals.
std::vector<Frame> sourceSignal(std::uint32_t index, std::size_t frames) {
    std::vector<Frame> block(frames);
    const double phase = 0.37 + 0.11 * static_cast<double>(index % 7);
    const double amp = 0.11 + 0.03 * static_cast<double>(index % 5);
    for (std::size_t f = 0; f < frames; ++f) {
        const double t = static_cast<double>(f);
        block[f].l = static_cast<float>(amp * std::sin(phase * t + static_cast<double>(index)));
        block[f].r = static_cast<float>(amp * std::cos(0.53 * t + static_cast<double>(index) * 0.7));
    }
    return block;
}

struct Fixture {
    SparseState state;
    std::vector<std::uint32_t> inputIds;
    std::vector<std::uint32_t> outputIds;
};

Fixture partialRoster(int tier, std::size_t inputs, std::size_t outputs) {
    Fixture fixture;
    fixture.state = mustOk(createRouter(tier), "createRouter");
    for (std::size_t i = 0; i < inputs; ++i) fixture.inputIds.push_back(addOk(fixture.state, ChannelKind::Input));
    for (std::size_t j = 0; j < outputs; ++j) fixture.outputIds.push_back(addOk(fixture.state, ChannelKind::Output));
    return fixture;
}

// Concentrated max-edge fill: first 8 inputs to every output, distinct
// gains so gain misassignment is visible.
void fillMaxEdges(Fixture& fixture, bool variedGains) {
    std::vector<SendRequest> requests;
    for (const std::uint32_t to : fixture.outputIds)
        for (std::size_t i = 0; i < 8; ++i)
            requests.push_back(SendRequest{fixture.inputIds[i], to,
                                           variedGains ? -12.0 + 2.0 * static_cast<double>(i % 7) : 0.0});
    fixture.state = mustOk(connectBatch(fixture.state, requests), "max-edge fill admitted");
}

// Dense reference, computed straight from SparseState + levels(), in
// input-major order. Per output the accumulation sequence is input
// roster order -- the same sequence as the compiled execution order.
std::vector<std::vector<Frame>> denseReference(const SparseState& state,
                                               const std::vector<std::vector<Frame>>& inputs,
                                               const std::vector<std::uint32_t>& inputIds,
                                               const std::vector<std::uint32_t>& outputIds) {
    std::vector<std::vector<Frame>> outputs(outputIds.size());
    for (std::size_t j = 0; j < outputIds.size(); ++j)
        outputs[j].assign(inputs.empty() ? 0 : inputs.front().size(), Frame{});
    for (const GateLevel& level : levels(state)) {
        if (!level.open) continue;
        std::size_t i = 0, j = 0;
        for (std::size_t k = 0; k < inputIds.size(); ++k)
            if (inputIds[k] == level.from) i = k;
        for (std::size_t k = 0; k < outputIds.size(); ++k)
            if (outputIds[k] == level.to) j = k;
        const double gainDb = [&] {
            for (const Edge& edge : state.edges())
                if (edge.from == level.from && edge.to == level.to) return edge.gain;
            return 0.0;
        }();
        const Frame gain{static_cast<float>(std::pow(10.0, gainDb / 20.0)),
                         static_cast<float>(std::pow(10.0, gainDb / 20.0))};
        for (std::size_t f = 0; f < inputs[i].size(); ++f) outputs[j][f].add(inputs[i][f], gain);
    }
    return outputs;
}

struct Blocks {
    std::vector<std::unique_ptr<std::vector<Frame>>> inputStorage;
    std::vector<std::unique_ptr<std::vector<Frame>>> outputStorage;
    std::unique_ptr<std::vector<Frame>> extraStorage;
    std::vector<ConstChannelBlock> inputs;
    std::vector<ChannelBlock> outputs;
};

Blocks makeBlocks(const Fixture& fixture, std::size_t frames, bool loudOutputs) {
    Blocks blocks;
    for (std::size_t i = 0; i < fixture.inputIds.size(); ++i) {
        blocks.inputStorage.push_back(std::make_unique<std::vector<Frame>>(sourceSignal(
            static_cast<std::uint32_t>(i), frames)));
        blocks.inputs.push_back(ConstChannelBlock{fixture.inputIds[i], *blocks.inputStorage.back()});
    }
    for (std::size_t j = 0; j < fixture.outputIds.size(); ++j) {
        // Loud garbage proves process zeroes before accumulating.
        blocks.outputStorage.push_back(std::make_unique<std::vector<Frame>>(
            frames, loudOutputs ? Frame{7.0f, -7.0f} : Frame{}));
        blocks.outputs.push_back(ChannelBlock{fixture.outputIds[j], *blocks.outputStorage.back()});
    }
    return blocks;
}

// Snapshot every output's bytes, then require byte-identity after a
// rejected process.
void checkRejectedByteIdentical(Executor& executor, const Executor::Ticket& ticket, Blocks& blocks,
                                const char* message) {
    std::vector<std::vector<Frame>> before;
    for (const ChannelBlock& block : blocks.outputs)
        before.emplace_back(block.frames.begin(), block.frames.end());
    check(!executor.process(ticket, blocks.inputs, blocks.outputs), message);
    check(blocks.outputs.size() == before.size(), "output block count unchanged on rejection");
    for (std::size_t j = 0; j < before.size(); ++j) {
        check(blocks.outputs[j].frames.size() == before[j].size(), "frame count unchanged on rejection");
        check(std::memcmp(blocks.outputs[j].frames.data(), before[j].data(),
                          before[j].size() * sizeof(Frame)) == 0,
              "rejected process leaves every output byte-identical");
    }
}

void checkMatchesDense(Executor& executor, const Executor::Ticket& ticket, const Fixture& fixture,
                       Blocks& blocks) {
    check(executor.process(ticket, blocks.inputs, blocks.outputs),
          "process accepts the current ticket");
    std::vector<std::vector<Frame>> inputs;
    for (const auto& storage : blocks.inputStorage) inputs.push_back(*storage);
    const auto expected = denseReference(fixture.state, inputs, fixture.inputIds, fixture.outputIds);
    for (std::size_t j = 0; j < expected.size(); ++j)
        for (std::size_t f = 0; f < expected[j].size(); ++f)
            check((*blocks.outputStorage[j])[f].l == expected[j][f].l &&
                      (*blocks.outputStorage[j])[f].r == expected[j][f].r,
                  "sparse output matches dense reference bit-for-bit");
}

void maxEdgesMatchDenseAtEveryTier() {
    for (const int tier : {16, 32, 64, 128}) {
        Fixture fixture = partialRoster(tier, static_cast<std::size_t>(tier),
                                        static_cast<std::size_t>(tier));
        fillMaxEdges(fixture, true);
        fixture.state = mustOk(start(fixture.state), "start");
        check(fixture.state.edgeCount() == static_cast<std::size_t>(tier) * 8, "at max edges");
        Executor executor;
        const Executor::Ticket ticket = mustInstall(executor, fixture.state, "install max-edge plan");
        check(executor.edgeCount() == static_cast<std::size_t>(tier) * 8, "every Open edge compiled");
        check(executor.inputCount() == static_cast<std::size_t>(tier) &&
                  executor.outputCount() == static_cast<std::size_t>(tier),
              "full roster compiled");
        Blocks blocks = makeBlocks(fixture, 480, true);
        checkMatchesDense(executor, ticket, fixture, blocks);
    }
}

void gatesProduceSilence() {
    Fixture fixture = partialRoster(16, 4, 3);
    connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[0], 0.0);
    connectOk(fixture.state, fixture.inputIds[1], fixture.outputIds[0], -6.0);
    connectOk(fixture.state, fixture.inputIds[2], fixture.outputIds[1], 0.0);
    connectOk(fixture.state, fixture.inputIds[3], fixture.outputIds[2], -60.0); // send off
    connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[2], 0.0);

    Executor executor;
    check(!executor.installed() && executor.generation() == 0, "executor starts uninstalled");
    // Stopped: install compiles zero edges and zeroes every output.
    const Executor::Ticket stoppedTicket = mustInstall(executor, fixture.state, "install stopped plan");
    check(executor.edgeCount() == 0, "stopped plan compiles no edges");
    Blocks blocks = makeBlocks(fixture, 64, true);
    check(executor.process(stoppedTicket, blocks.inputs, blocks.outputs), "stopped plan processes");
    for (const auto& storage : blocks.outputStorage)
        for (const Frame& frame : *storage) check(frame.l == 0.0f && frame.r == 0.0f, "stop is silent");

    fixture.state = mustOk(start(fixture.state), "start");
    const Executor::Ticket ticket = mustInstall(executor, fixture.state, "install running plan");
    check(ticket.generation == stoppedTicket.generation + 1, "install increments the generation");
    check(executor.edgeCount() == 4, "send-off edge excluded, other Open edges compiled");
    Blocks running = makeBlocks(fixture, 64, true);
    checkMatchesDense(executor, ticket, fixture, running);
    bool output2Sounds = false;
    for (const Frame& frame : *running.outputStorage[2])
        if (frame.l != 0.0f || frame.r != 0.0f) output2Sounds = true;
    check(output2Sounds, "output 2 sounds through its Open edge only");

    // The pre-start ticket is now stale: rejected and publishes nothing.
    Blocks staleBlocks = makeBlocks(fixture, 64, true);
    checkRejectedByteIdentical(executor, stoppedTicket, staleBlocks,
                               "stale ticket rejected after a new install");
}

void staleTicketRejectedAfterStopAndMute() {
    Fixture fixture = partialRoster(16, 2, 1);
    connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[0], 0.0);
    connectOk(fixture.state, fixture.inputIds[1], fixture.outputIds[0], 0.0);
    fixture.state = mustOk(start(fixture.state), "start");

    Executor executor;
    const Executor::Ticket live = mustInstall(executor, fixture.state, "install live plan");
    Blocks first = makeBlocks(fixture, 32, true);
    checkMatchesDense(executor, live, fixture, first);

    // Stop: new install silences; the old ticket must not play again.
    const SparseState stopped = mustOk(stop(fixture.state), "stop");
    const Executor::Ticket stoppedTicket = mustInstall(executor, stopped, "install stopped plan");
    check(executor.edgeCount() == 0, "stopped install compiles no edges");
    Blocks stale = makeBlocks(fixture, 32, true);
    checkRejectedByteIdentical(executor, live, stale, "old ticket rejected after stop install");
    Blocks silent = makeBlocks(fixture, 32, true);
    check(executor.process(stoppedTicket, silent.inputs, silent.outputs), "new ticket processes");
    for (const Frame& frame : *silent.outputStorage[0])
        check(frame.l == 0.0f && frame.r == 0.0f, "new ticket actually silences after stop");

    // Mute: same discipline, through the input-mute gate.
    const SparseState muted = mustOk(setMuted(fixture.state, fixture.inputIds[0], true), "mute input");
    const Executor::Ticket mutedTicket = mustInstall(executor, muted, "install muted plan");
    check(executor.edgeCount() == 1, "input mute excludes its edge");
    Blocks staleAgain = makeBlocks(fixture, 32, true);
    checkRejectedByteIdentical(executor, stoppedTicket, staleAgain, "old ticket rejected after mute install");
    Blocks mutedBlocks = makeBlocks(fixture, 32, true);
    check(executor.process(mutedTicket, mutedBlocks.inputs, mutedBlocks.outputs), "muted ticket processes");
    // Output 0 still sounds through the unmuted source, matching dense.
    Fixture mutedFixture = fixture;
    mutedFixture.state = muted;
    checkMatchesDense(executor, mutedTicket, mutedFixture, mutedBlocks);

    // Reinstalling the identical state still advances the generation.
    const Executor::Ticket again = mustInstall(executor, muted, "reinstall identical state");
    check(again.generation == mutedTicket.generation + 1, "identical reinstall still advances");
    Blocks staleThird = makeBlocks(fixture, 32, true);
    checkRejectedByteIdentical(executor, mutedTicket, staleThird, "prior ticket stale after reinstall");
}

void foreignTicketWithSameRevisionRejected() {
    // Two independent executors, two different states with the same
    // SparseState revision (both built with identical operation counts).
    auto build = [](bool muteFirst) {
        Fixture fixture = partialRoster(16, 2, 1);
        connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[0], 0.0);
        connectOk(fixture.state, fixture.inputIds[1], fixture.outputIds[0], 0.0);
        fixture.state = mustOk(start(fixture.state), "start");
        if (muteFirst)
            fixture.state = mustOk(setMuted(fixture.state, fixture.inputIds[0], true), "mute");
        else
            fixture.state = mustOk(setMuted(fixture.state, fixture.inputIds[0], false), "unmute no-op");
        return fixture;
    };
    Fixture live = build(false);
    Fixture muted = build(true);
    check(live.state.revision() == muted.state.revision(), "both states share a revision");
    Executor first, second;
    const Executor::Ticket liveTicket = mustInstall(first, live.state, "first install");
    const Executor::Ticket mutedTicket = mustInstall(second, muted.state, "second install");
    check(liveTicket.generation == mutedTicket.generation, "both are first installs (generation 1)");
    check(liveTicket.instance != mutedTicket.instance, "tickets name different executors");
    Blocks blocks = makeBlocks(live, 32, true);
    checkRejectedByteIdentical(first, mutedTicket, blocks,
                               "foreign ticket rejected despite matching revision and generation");
    checkMatchesDense(first, liveTicket, live, blocks);
    // A forged ticket with the right generation but a wrong fingerprint
    // is also rejected: the fingerprint is a consistency check, and
    // only the real issued ticket carries it.
    Executor::Ticket forged = liveTicket;
    forged.fingerprint ^= 1;
    Blocks forgedBlocks = makeBlocks(live, 32, true);
    checkRejectedByteIdentical(first, forged, forgedBlocks, "forged fingerprint rejected");
}

void failedInstallKeepsCurrentPlan() {
    Fixture fixture = partialRoster(16, 2, 1);
    connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[0]);
    fixture.state = mustOk(start(fixture.state), "start");
    Executor executor;
    const Executor::Ticket good = mustInstall(executor, fixture.state, "install good plan");

    TierBudget custom = tierBudget(16).value();
    custom.inputs = 1;
    SparseState customState(custom);
    check(!executor.install(customState).has_value(), "non-tier budget install fails");
    SparseState unknownTier(TierBudget{8, 8, 8, 64, 8, 4});
    check(!executor.install(unknownTier).has_value(), "unknown tier install fails");
    check(executor.currentTicket() == good && executor.edgeCount() == 1,
          "failed installs leave the current ticket and plan untouched");
    Blocks blocks = makeBlocks(fixture, 16, true);
    check(executor.process(good, blocks.inputs, blocks.outputs), "current ticket still plays");

    // A failed install does not excuse ignoring a later stop: install
    // the stopped state and the new ticket silences, the old one dies.
    const SparseState stopped = mustOk(stop(fixture.state), "stop");
    const Executor::Ticket stoppedTicket = mustInstall(executor, stopped, "install stop after failures");
    Blocks stale = makeBlocks(fixture, 16, true);
    checkRejectedByteIdentical(executor, good, stale, "old ticket stale after stop install");
    Blocks silent = makeBlocks(fixture, 16, true);
    check(executor.process(stoppedTicket, silent.inputs, silent.outputs), "stop ticket processes");
    check(silent.outputStorage[0]->at(0).l == 0.0f, "stop silences after failed installs");
}

void reorderKeepsIdentity() {
    Fixture fixture = partialRoster(16, 3, 2);
    connectOk(fixture.state, fixture.inputIds[2], fixture.outputIds[1], -3.0);
    connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[1], 0.0);
    fixture.state = mustOk(start(fixture.state), "start");
    Executor executor;
    const Executor::Ticket before = mustInstall(executor, fixture.state, "install before reorder");
    Blocks first = makeBlocks(fixture, 32, true);
    checkMatchesDense(executor, before, fixture, first);

    std::vector<std::uint32_t> order(fixture.state.display().begin(), fixture.state.display().end());
    std::reverse(order.begin(), order.end());
    fixture.state = mustOk(reorderChannels(fixture.state, order), "reorder display");
    const Executor::Ticket after = mustInstall(executor, fixture.state, "install after reorder");
    Blocks second = makeBlocks(fixture, 32, true);
    checkMatchesDense(executor, after, fixture, second);
    check(second.outputStorage[1]->at(0).l == first.outputStorage[1]->at(0).l,
          "reorder changes neither identity nor sound");
}

void boundaryRejectionsPublishNothing() {
    Fixture fixture = partialRoster(16, 2, 1);
    connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[0], 0.0);
    connectOk(fixture.state, fixture.inputIds[1], fixture.outputIds[0], 0.0);
    fixture.state = mustOk(start(fixture.state), "start");
    Executor executor;
    const Executor::Ticket ticket = mustInstall(executor, fixture.state, "install boundary plan");

    // Unknown id.
    {
        Blocks blocks = makeBlocks(fixture, 16, true);
        blocks.inputs[0].id = 9999;
        checkRejectedByteIdentical(executor, ticket, blocks, "unknown input id rejected");
    }
    // Duplicate id (and missing roster member).
    {
        Blocks blocks = makeBlocks(fixture, 16, true);
        blocks.inputs[1].id = blocks.inputs[0].id;
        checkRejectedByteIdentical(executor, ticket, blocks, "duplicate input id rejected");
    }
    // Mismatched frame counts.
    {
        Blocks blocks = makeBlocks(fixture, 16, true);
        blocks.extraStorage = std::make_unique<std::vector<Frame>>(17, Frame{1.0f, 1.0f});
        blocks.outputs[0].frames = *blocks.extraStorage;
        checkRejectedByteIdentical(executor, ticket, blocks, "mismatched frame counts rejected");
    }
    // Zero frames.
    {
        Blocks blocks = makeBlocks(fixture, 0, true);
        checkRejectedByteIdentical(executor, ticket, blocks, "zero frames rejected");
    }
    // Over the frame bound (heap fixture, past the 1 MiB stack concern).
    {
        Blocks blocks = makeBlocks(fixture, kMaxBlockFrames + 1, true);
        checkRejectedByteIdentical(executor, ticket, blocks, "over-bound block rejected");
    }
    // Aliasing: output shares storage with an input.
    {
        Blocks blocks = makeBlocks(fixture, 16, true);
        const std::vector<Frame> inputBefore = *blocks.inputStorage[0];
        blocks.outputs[0].frames = std::span<Frame>(blocks.inputStorage[0]->data(), 16);
        checkRejectedByteIdentical(executor, ticket, blocks, "aliased input/output rejected");
        check(std::memcmp(blocks.inputStorage[0]->data(), inputBefore.data(),
                          inputBefore.size() * sizeof(Frame)) == 0,
              "aliased rejection leaves input storage byte-identical");
    }
    // Missing input block.
    {
        Blocks blocks = makeBlocks(fixture, 16, true);
        std::vector<ConstChannelBlock> shortInputs(blocks.inputs.begin(), blocks.inputs.end() - 1);
        const std::vector<Frame> before = *blocks.outputStorage[0];
        check(!executor.process(ticket, shortInputs, blocks.outputs), "missing input block rejected");
        check(std::memcmp(blocks.outputStorage[0]->data(), before.data(),
                          before.size() * sizeof(Frame)) == 0,
              "missing input block publishes nothing");
    }
    // Non-finite input samples: NaN and +/-inf are rejected, never
    // propagated into the outputs.
    for (const float bad : {std::numeric_limits<float>::quiet_NaN(),
                            std::numeric_limits<float>::infinity(),
                            -std::numeric_limits<float>::infinity()}) {
        Blocks blocks = makeBlocks(fixture, 16, true);
        (*blocks.inputStorage[0])[3].l = bad;
        checkRejectedByteIdentical(executor, ticket, blocks, "non-finite input sample rejected");
    }
}

void aliasSweepAtEveryTierRejectsOverlapsAndAcceptsTouching() {
    for (const int tier : {16, 32, 64, 128}) {
        Fixture fixture = partialRoster(tier, static_cast<std::size_t>(tier),
                                        static_cast<std::size_t>(tier));
        connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[0], 0.0);
        fixture.state = mustOk(start(fixture.state), "alias: start");
        Executor executor;
        const Executor::Ticket ticket = mustInstall(executor, fixture.state, "alias: install");
        constexpr std::size_t frames = 4;

        // Input-input overlap.
        {
            Blocks blocks = makeBlocks(fixture, frames, true);
            blocks.inputs[1].frames = blocks.inputs[0].frames;
            checkRejectedByteIdentical(executor, ticket, blocks,
                                       "input-input overlap rejected at every tier");
        }
        // Output-output overlap.
        {
            Blocks blocks = makeBlocks(fixture, frames, true);
            blocks.outputs[1].frames = std::span<Frame>(blocks.outputs[0].frames.data(), frames);
            checkRejectedByteIdentical(executor, ticket, blocks,
                                       "output-output overlap rejected at every tier");
        }
        // Partial input/output overlap, in both pointer orders. Equal
        // lengths keep shape validation green so the alias check rejects.
        for (const bool outputFirst : {false, true}) {
            Blocks blocks = makeBlocks(fixture, frames, true);
            blocks.extraStorage =
                std::make_unique<std::vector<Frame>>(2 * frames, Frame{1.25f, -1.25f});
            std::vector<Frame>& backing = *blocks.extraStorage;
            if (outputFirst) {
                blocks.outputs[0].frames = std::span<Frame>(backing.data(), frames);
                blocks.inputs[0].frames =
                    std::span<const Frame>(backing.data() + 1, frames);
            } else {
                blocks.inputs[0].frames =
                    std::span<const Frame>(backing.data(), frames);
                blocks.outputs[0].frames = std::span<Frame>(backing.data() + 1, frames);
            }
            const std::vector<Frame> backingBefore = backing;
            checkRejectedByteIdentical(executor, ticket, blocks,
                                       "partial input/output overlap rejected at every tier");
            check(std::memcmp(backing.data(), backingBefore.data(),
                              backingBefore.size() * sizeof(Frame)) == 0,
                  "partial overlap rejection leaves shared backing byte-identical");
        }
        // Touching half-open ranges are disjoint. Carve adjacent input
        // and output ranges from one backing buffer; only input 0 feeds
        // output 0, so output 0 reproduces input 0 while output 1 is zero.
        {
            Blocks blocks = makeBlocks(fixture, frames, true);
            blocks.extraStorage = std::make_unique<std::vector<Frame>>(4 * frames);
            std::vector<Frame>& backing = *blocks.extraStorage;
            for (std::size_t f = 0; f < frames; ++f) {
                const float v = 0.125f * static_cast<float>(f + 1);
                backing[f] = Frame{v, -v};
                backing[frames + f] = Frame{2.0f * v, -2.0f * v};
                backing[2 * frames + f] = Frame{7.0f, -7.0f};
                backing[3 * frames + f] = Frame{9.0f, -9.0f};
            }
            blocks.inputs[0].frames = std::span<const Frame>(backing.data(), frames);
            blocks.inputs[1].frames =
                std::span<const Frame>(backing.data() + frames, frames);
            blocks.outputs[0].frames =
                std::span<Frame>(backing.data() + 2 * frames, frames);
            blocks.outputs[1].frames =
                std::span<Frame>(backing.data() + 3 * frames, frames);
            const std::vector<Frame> inputsBefore(backing.begin(), backing.begin() + 2 * frames);
            check(executor.process(ticket, blocks.inputs, blocks.outputs),
                  "touching half-open input/output ranges accepted at every tier");
            for (std::size_t f = 0; f < frames; ++f) {
                check(backing[2 * frames + f].l == inputsBefore[f].l &&
                          backing[2 * frames + f].r == inputsBefore[f].r,
                      "touching output 0 reproduces input 0");
                check(backing[3 * frames + f].l == 0.0f &&
                          backing[3 * frames + f].r == 0.0f,
                      "touching output 1 is zeroed");
            }
            check(std::memcmp(backing.data(), inputsBefore.data(),
                              inputsBefore.size() * sizeof(Frame)) == 0,
                  "accepted touching ranges leave inputs byte-identical");
        }
    }
}

void extremeFiniteInputsRejectedByUpperBound() {
    // One positive and one negative extreme: each input alone is
    // finite, but |gain| * block peak exceeds float range, so the
    // whole block is rejected and no non-finite value is published.
    for (const float extreme : {3.0e38f, -3.0e38f}) {
        Fixture fixture = partialRoster(16, 1, 1);
        connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[0], 12.0);
        fixture.state = mustOk(start(fixture.state), "start");
        Executor executor;
        const Executor::Ticket ticket = mustInstall(executor, fixture.state, "install extreme plan");
        Blocks blocks = makeBlocks(fixture, 4, true);
        for (Frame& frame : *blocks.inputStorage[0]) frame = Frame{extreme, extreme};
        checkRejectedByteIdentical(executor, ticket, blocks,
                                   "over-bound extreme input rejected, outputs untouched");
    }
    // Individually in range, jointly over bound: two unity sends of
    // 2e38 sum to 4e38 > float max. The per-output sum, not each
    // edge alone, decides.
    {
        Fixture fixture = partialRoster(16, 2, 1);
        connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[0], 0.0);
        connectOk(fixture.state, fixture.inputIds[1], fixture.outputIds[0], 0.0);
        fixture.state = mustOk(start(fixture.state), "start");
        Executor executor;
        const Executor::Ticket ticket = mustInstall(executor, fixture.state, "install fan-in bound plan");
        Blocks blocks = makeBlocks(fixture, 4, true);
        for (Frame& frame : *blocks.inputStorage[0]) frame = Frame{2.0e38f, 2.0e38f};
        for (Frame& frame : *blocks.inputStorage[1]) frame = Frame{2.0e38f, 2.0e38f};
        checkRejectedByteIdentical(executor, ticket, blocks, "jointly over-bound fan-in rejected");
    }
    // Just inside the bound: 8e37 at +12 dB stays below float max and
    // processes to a finite value, proving the bound is not a clamp.
    {
        Fixture fixture = partialRoster(16, 1, 1);
        connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[0], 12.0);
        fixture.state = mustOk(start(fixture.state), "start");
        Executor executor;
        const Executor::Ticket ticket = mustInstall(executor, fixture.state, "install in-bound plan");
        Blocks blocks = makeBlocks(fixture, 4, true);
        for (Frame& frame : *blocks.inputStorage[0]) frame = Frame{8.0e37f, -8.0e37f};
        check(executor.process(ticket, blocks.inputs, blocks.outputs), "in-bound extreme processes");
        check(std::isfinite((*blocks.outputStorage[0])[0].l) &&
                  (*blocks.outputStorage[0])[0].l > 1.0e38f,
              "in-bound result is finite and unclamped");
    }
}

void normalAboveUnityIsNotClamped() {
    // Ordinary values above 1.0 are legal and pass through untouched,
    // exactly as the dense reference computes them.
    Fixture fixture = partialRoster(16, 2, 1);
    connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[0], 0.0);
    connectOk(fixture.state, fixture.inputIds[1], fixture.outputIds[0], -6.0);
    fixture.state = mustOk(start(fixture.state), "start");
    Executor executor;
    const Executor::Ticket ticket = mustInstall(executor, fixture.state, "install above-unity plan");
    Blocks blocks = makeBlocks(fixture, 8, true);
    for (Frame& frame : *blocks.inputStorage[0]) frame = Frame{2.0f, 1.5f};
    for (Frame& frame : *blocks.inputStorage[1]) frame = Frame{2.0f, 2.0f};
    checkMatchesDense(executor, ticket, fixture, blocks);
    check((*blocks.outputStorage[0])[0].l > 1.0f, "above-unity result is not clamped to 1.0");
}

void floatPeakEnvelopeBoundaryAtEightFanIn() {
    // The envelope replays float accumulation exactly, so at the
    // float boundary it answers exactly: eight unity sends of
    // FLT_MAX/8 accumulate to FLT_MAX with no rounding, and the
    // block is accepted at full scale (not clamped, not rejected).
    // One ulp above that peak, the eighth float addition overflows
    // and the whole block is rejected byte-identically.
    const float floatMax = std::numeric_limits<float>::max();
    const float quarter = floatMax / 8.0f;
    check(quarter * 8.0f == floatMax, "FLT_MAX/8 is exactly representable");
    Fixture fixture = partialRoster(16, 8, 1);
    for (std::size_t i = 0; i < 8; ++i) connectOk(fixture.state, fixture.inputIds[i], fixture.outputIds[0], 0.0);
    fixture.state = mustOk(start(fixture.state), "start");
    Executor executor;
    const Executor::Ticket ticket = mustInstall(executor, fixture.state, "install fan-in envelope plan");
    {
        Blocks blocks = makeBlocks(fixture, 4, true);
        for (auto& storage : blocks.inputStorage)
            for (Frame& frame : *storage) frame = Frame{quarter, -quarter};
        check(executor.process(ticket, blocks.inputs, blocks.outputs),
              "exact FLT_MAX envelope is accepted");
        check((*blocks.outputStorage[0])[0].l == floatMax && (*blocks.outputStorage[0])[0].r == -floatMax,
              "exact FLT_MAX result is published unclamped");
    }
    {
        const float above = std::nextafter(quarter, floatMax);
        Blocks blocks = makeBlocks(fixture, 4, true);
        for (auto& storage : blocks.inputStorage)
            for (Frame& frame : *storage) frame = Frame{above, above};
        checkRejectedByteIdentical(executor, ticket, blocks,
                                   "one ulp over the FLT_MAX envelope is rejected");
    }
}

void fanInCapIsRespectedByExecution() {
    Fixture fixture = partialRoster(16, 9, 1);
    for (std::size_t i = 0; i < 8; ++i) connectOk(fixture.state, fixture.inputIds[i], fixture.outputIds[0]);
    check(!connect(fixture.state, fixture.inputIds[8], fixture.outputIds[0]).ok,
          "ninth fan-in edge rejected by admission");
    fixture.state = mustOk(start(fixture.state), "start");
    Executor executor;
    const Executor::Ticket ticket = mustInstall(executor, fixture.state, "install fan-in plan");
    check(executor.edgeCount() == 8, "execution carries exactly the admitted fan-in");
    Blocks blocks = makeBlocks(fixture, 24, true);
    checkMatchesDense(executor, ticket, fixture, blocks);
}

} // namespace

int main() {
    maxEdgesMatchDenseAtEveryTier();
    gatesProduceSilence();
    staleTicketRejectedAfterStopAndMute();
    foreignTicketWithSameRevisionRejected();
    failedInstallKeepsCurrentPlan();
    reorderKeepsIdentity();
    boundaryRejectionsPublishNothing();
    aliasSweepAtEveryTierRejectsOverlapsAndAcceptsTouching();
    extremeFiniteInputsRejectedByUpperBound();
    normalAboveUnityIsNotClamped();
    floatPeakEnvelopeBoundaryAtEightFanIn();
    fanInCapIsRespectedByExecution();
    std::cout << "Sparse execution passed (device-free, tiers 16/32/64/128, pre-limiter)\n";
    return 0;
}
