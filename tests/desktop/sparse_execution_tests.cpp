// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/sparse_execution.hpp"

#include <cmath>
#include <cstdint>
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

Plan mustPrepare(const SparseState& state, const char* message) {
    std::optional<Plan> plan = prepare(state);
    check(plan.has_value(), message);
    check(plan->prepared() && plan->generation() == state.revision(), "plan binds its revision");
    return *plan;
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

Fixture fullRoster(int tier) {
    Fixture fixture;
    fixture.state = mustOk(createRouter(tier), "createRouter");
    for (int i = 0; i < tier; ++i) fixture.inputIds.push_back(addOk(fixture.state, ChannelKind::Input));
    for (int j = 0; j < tier; ++j) fixture.outputIds.push_back(addOk(fixture.state, ChannelKind::Output));
    return fixture;
}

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

void checkMatchesDense(const Plan& plan, const Fixture& fixture, Blocks& blocks) {
    check(process(plan, plan.generation(), plan.token(), blocks.inputs, blocks.outputs),
          "process accepts a current plan");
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
        Fixture fixture = fullRoster(tier);
        fillMaxEdges(fixture, true);
        fixture.state = mustOk(start(fixture.state), "start");
        check(fixture.state.edgeCount() == static_cast<std::size_t>(tier) * 8, "at max edges");
        const Plan plan = mustPrepare(fixture.state, "prepare max-edge plan");
        check(plan.edgeCount() == static_cast<std::size_t>(tier) * 8, "every Open edge compiled");
        check(plan.inputCount() == static_cast<std::size_t>(tier) &&
                  plan.outputCount() == static_cast<std::size_t>(tier),
              "full roster compiled");
        Blocks blocks = makeBlocks(fixture, 480, true);
        checkMatchesDense(plan, fixture, blocks);
    }
}

void gatesProduceSilence() {
    Fixture fixture = partialRoster(16, 4, 3);
    connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[0], 0.0);
    connectOk(fixture.state, fixture.inputIds[1], fixture.outputIds[0], -6.0);
    connectOk(fixture.state, fixture.inputIds[2], fixture.outputIds[1], 0.0);
    connectOk(fixture.state, fixture.inputIds[3], fixture.outputIds[2], -60.0); // send off
    connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[2], 0.0);

    // Stopped: plan compiles zero edges and zeroes every output.
    Plan stoppedPlan = mustPrepare(fixture.state, "prepare stopped plan");
    check(stoppedPlan.edgeCount() == 0, "stopped plan compiles no edges");
    Blocks blocks = makeBlocks(fixture, 64, true);
    check(process(stoppedPlan, stoppedPlan.generation(), stoppedPlan.token(), blocks.inputs,
                  blocks.outputs),
          "stopped plan processes");
    for (const auto& storage : blocks.outputStorage)
        for (const Frame& frame : *storage) check(frame.l == 0.0f && frame.r == 0.0f, "stop is silent");

    fixture.state = mustOk(start(fixture.state), "start");
    Plan plan = mustPrepare(fixture.state, "prepare running plan");
    check(plan.edgeCount() == 4, "send-off edge excluded, other Open edges compiled");
    Blocks running = makeBlocks(fixture, 64, true);
    checkMatchesDense(plan, fixture, running);
    bool output2Sounds = false;
    for (const Frame& frame : *running.outputStorage[2])
        if (frame.l != 0.0f || frame.r != 0.0f) output2Sounds = true;
    check(output2Sounds, "output 2 sounds through its Open edge only");

    // Input mute: old plan is generation-stale; re-prepared plan is silent
    // on the muted source's only output.
    SparseState muted = mustOk(setMuted(fixture.state, fixture.inputIds[0], true), "mute input");
    check(!process(plan, muted.revision(), plan.token(), running.inputs, running.outputs),
          "stale plan rejected after mute advances the revision");
    Plan mutedPlan = mustPrepare(muted, "prepare muted plan");
    check(mutedPlan.edgeCount() == 2, "only the unmuted Open edges survive input mute");
    Blocks mutedBlocks = makeBlocks(fixture, 64, true);
    check(process(mutedPlan, mutedPlan.generation(), mutedPlan.token(), mutedBlocks.inputs,
                  mutedBlocks.outputs),
          "muted plan processes");
    // Output 2's only Open edge was the muted source's; output 0 keeps
    // the unmuted -6 dB send, so silence is checked on output 2.
    for (const Frame& frame : *mutedBlocks.outputStorage[2]) check(frame.l == 0.0f && frame.r == 0.0f,
                                                                   "input mute silences its sends");

    // Output mute closes only that bus; send-off and disable exclude too.
    SparseState busMuted = mustOk(setMuted(fixture.state, fixture.outputIds[1], true), "mute output");
    Plan busPlan = mustPrepare(busMuted, "prepare output-muted plan");
    check(busPlan.edgeCount() == 3, "output mute excludes only its edges");
    SparseState disabled = mustOk(
        setEdge(fixture.state, fixture.inputIds[1], fixture.outputIds[0], EdgePatch{.enabled = false}),
        "disable edge");
    check(mustPrepare(disabled, "prepare disabled plan").edgeCount() == 3,
          "disabled edge excluded from compilation");
    SparseState off = mustOk(
        setEdge(fixture.state, fixture.inputIds[1], fixture.outputIds[0], EdgePatch{.gain = -60.0}),
        "send off");
    check(mustPrepare(off, "prepare send-off plan").edgeCount() == 3, "new send-off excluded");
}

void reorderKeepsIdentity() {
    Fixture fixture = partialRoster(16, 3, 2);
    connectOk(fixture.state, fixture.inputIds[2], fixture.outputIds[1], -3.0);
    connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[1], 0.0);
    fixture.state = mustOk(start(fixture.state), "start");
    const Plan before = mustPrepare(fixture.state, "prepare before reorder");
    Blocks first = makeBlocks(fixture, 32, true);
    checkMatchesDense(before, fixture, first);

    std::vector<std::uint32_t> order(fixture.state.display().begin(), fixture.state.display().end());
    std::reverse(order.begin(), order.end());
    fixture.state = mustOk(reorderChannels(fixture.state, order), "reorder display");
    const Plan after = mustPrepare(fixture.state, "prepare after reorder");
    check(after.inputIds() == before.inputIds() && after.outputIds() == before.outputIds(),
          "reorder does not move roster slots");
    check(after.edges().size() == before.edges().size(), "reorder keeps compiled edges");
    Blocks second = makeBlocks(fixture, 32, true);
    checkMatchesDense(after, fixture, second);
    check(second.outputStorage[1]->at(0).l == first.outputStorage[1]->at(0).l,
          "reorder changes neither identity nor sound");
}

void rejectedPrepareKeepsPreviousPlan() {
    Fixture fixture = partialRoster(16, 2, 1);
    connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[0]);
    fixture.state = mustOk(start(fixture.state), "start");
    const Plan good = mustPrepare(fixture.state, "prepare good plan");

    // A state built on a budget that is not one of the four tiers.
    SparseState alien = mustOk(createRouter(16), "alien base");
    TierBudget custom = tierBudget(16).value();
    custom.inputs = 1;
    SparseState customState(custom);
    Plan out = good;
    check(!prepare(customState, out), "non-tier budget rejected");
    check(out.generation() == good.generation() && out.token() == good.token() &&
              out.edgeCount() == good.edgeCount(),
          "rejected prepare leaves the previous plan untouched");
    SparseState unknownTier(TierBudget{8, 8, 8, 64, 8, 4});
    check(!prepare(unknownTier, out), "unknown tier rejected");
    check(out.token() == good.token(), "unknown-tier rejection also preserves the plan");
    Blocks blocks = makeBlocks(fixture, 16, true);
    check(process(good, good.generation(), good.token(), blocks.inputs, blocks.outputs),
          "previous plan still processes after rejected prepares");
}

void boundaryRejectionsPublishNothing() {
    Fixture fixture = partialRoster(16, 2, 1);
    connectOk(fixture.state, fixture.inputIds[0], fixture.outputIds[0], 0.0);
    connectOk(fixture.state, fixture.inputIds[1], fixture.outputIds[0], 0.0);
    fixture.state = mustOk(start(fixture.state), "start");
    const Plan plan = mustPrepare(fixture.state, "prepare boundary plan");
    Blocks good = makeBlocks(fixture, 16, true);
    auto expectRejected = [&](Blocks& blocks, const char* message) {
        const std::vector<Frame> before(blocks.outputs[0].frames.begin(), blocks.outputs[0].frames.end());
        check(!process(plan, plan.generation(), plan.token(), blocks.inputs, blocks.outputs), message);
        bool untouched = blocks.outputs[0].frames.size() == before.size();
        for (std::size_t f = 0; f < before.size() && untouched; ++f)
            untouched = blocks.outputs[0].frames[f].l == before[f].l &&
                        blocks.outputs[0].frames[f].r == before[f].r;
        check(untouched, "rejected process publishes nothing");
    };

    // Wrong generation / token.
    check(!process(plan, plan.generation() + 1, plan.token(), good.inputs, good.outputs),
          "wrong generation rejected");
    check(!process(plan, plan.generation(), plan.token() ^ 1, good.inputs, good.outputs),
          "wrong token rejected");
    check(!process(Plan{}, 0, 0, good.inputs, good.outputs), "unprepared plan rejected");

    // Unknown id.
    {
        Blocks blocks = makeBlocks(fixture, 16, true);
        blocks.inputs[0].id = 9999;
        expectRejected(blocks, "unknown input id rejected");
    }
    // Duplicate id (and missing roster member).
    {
        Blocks blocks = makeBlocks(fixture, 16, true);
        blocks.inputs[1].id = blocks.inputs[0].id;
        expectRejected(blocks, "duplicate input id rejected");
    }
    // Mismatched frame counts.
    {
        Blocks blocks = makeBlocks(fixture, 16, true);
        blocks.extraStorage = std::make_unique<std::vector<Frame>>(17, Frame{1.0f, 1.0f});
        blocks.outputs[0].frames = *blocks.extraStorage;
        expectRejected(blocks, "mismatched frame counts rejected");
    }
    // Zero frames.
    {
        Blocks blocks = makeBlocks(fixture, 0, true);
        expectRejected(blocks, "zero frames rejected");
    }
    // Over the frame bound (heap fixture, past the 1 MiB stack concern).
    {
        Blocks blocks = makeBlocks(fixture, kMaxBlockFrames + 1, true);
        expectRejected(blocks, "over-bound block rejected");
    }
    // Aliasing: output shares storage with an input.
    {
        Blocks blocks = makeBlocks(fixture, 16, true);
        blocks.outputs[0].frames = std::span<Frame>(blocks.inputStorage[0]->data(), 16); // overlaps input 0
        check(!process(plan, plan.generation(), plan.token(), blocks.inputs, blocks.outputs),
              "aliased input/output rejected");
        check((*blocks.inputStorage[0])[0].l == sourceSignal(0, 16)[0].l,
              "aliased rejection leaves input storage untouched");
    }
    // Wrong block count.
    {
        Blocks blocks = makeBlocks(fixture, 16, true);
        std::vector<ConstChannelBlock> shortInputs(blocks.inputs.begin(), blocks.inputs.end() - 1);
        check(!process(plan, plan.generation(), plan.token(), shortInputs, blocks.outputs),
              "missing input block rejected");
    }
}

void fanInCapIsRespectedByExecution() {
    Fixture fixture = partialRoster(16, 9, 1);
    for (std::size_t i = 0; i < 8; ++i) connectOk(fixture.state, fixture.inputIds[i], fixture.outputIds[0]);
    check(!connect(fixture.state, fixture.inputIds[8], fixture.outputIds[0]).ok,
          "ninth fan-in edge rejected by admission");
    fixture.state = mustOk(start(fixture.state), "start");
    const Plan plan = mustPrepare(fixture.state, "prepare fan-in plan");
    check(plan.edgeCount() == 8, "execution carries exactly the admitted fan-in");
    Blocks blocks = makeBlocks(fixture, 24, true);
    checkMatchesDense(plan, fixture, blocks);
}

} // namespace

int main() {
    maxEdgesMatchDenseAtEveryTier();
    gatesProduceSilence();
    reorderKeepsIdentity();
    rejectedPrepareKeepsPreviousPlan();
    boundaryRejectionsPublishNothing();
    fanInCapIsRespectedByExecution();
    std::cout << "Sparse execution passed (device-free, tiers 16/32/64/128, pre-limiter)\n";
    return 0;
}
