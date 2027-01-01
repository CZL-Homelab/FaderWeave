// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/sparse_admission.hpp"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

using namespace fw;

void check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << "Failed: " << message << '\n';
        std::exit(1);
    }
}

bool approx(double a, double b, double eps = 1e-9) { return std::abs(a - b) < eps; }

SparseState mustOk(const AdmissionOutcome& outcome, const char* message) {
    check(outcome.ok, message);
    check(outcome.error == AdmissionError::None, "success carries no error");
    check(isCurrentReceipt(outcome.state, outcome.receipt), "receipt bound to returned state");
    return outcome.state;
}

void expectReject(const AdmissionOutcome& outcome, AdmissionError error,
                  const SparseState& before, const char* message) {
    check(!outcome.ok, message);
    check(outcome.error == error, "rejection carries the typed error");
    check(outcome.state == before, "rejection preserves the previous plan");
    check(outcome.receipt == detail::receiptFor(before), "rejection receipt binds the unchanged plan");
}

std::uint32_t addOk(SparseState& state, ChannelKind kind, const std::string& label = "") {
    AdmissionOutcome outcome = addChannel(state, kind, label);
    state = mustOk(outcome, "addChannel succeeds");
    return state.channels().back().id;
}

void connectOk(SparseState& state, std::uint32_t from, std::uint32_t to, double gain = 0.0) {
    state = mustOk(connect(state, from, to, gain), "connect succeeds");
}

std::vector<std::uint32_t> fullRoster(SparseState& state, int tier) {
    std::vector<std::uint32_t> ids;
    for (int i = 0; i < tier; ++i)
        ids.push_back(addOk(state, ChannelKind::Input, "in" + std::to_string(i + 1)));
    for (int j = 0; j < tier; ++j)
        ids.push_back(addOk(state, ChannelKind::Output, "out" + std::to_string(j + 1)));
    return ids; // First `tier` are inputs, the rest outputs.
}

void budgetsExactAtAllTiers() {
    const std::array<int, 4> tiers{16, 32, 64, 128};
    const std::array<std::size_t, 4> histories{4, 6, 8, 10};
    for (std::size_t t = 0; t < tiers.size(); ++t) {
        const std::optional<TierBudget> budget = tierBudget(tiers[t]);
        check(budget.has_value(), "tier budget exists");
        check(budget->tier == tiers[t], "budget tier matches");
        check(budget->inputs == static_cast<std::size_t>(tiers[t]), "inputs budget exact");
        check(budget->outputs == static_cast<std::size_t>(tiers[t]), "outputs budget exact");
        check(budget->edges == static_cast<std::size_t>(tiers[t]) * 8, "edges budget exact (tier x fanIn)");
        check(budget->fanIn == 8, "fan-in budget exact");
        check(budget->history == histories[t], "history budget exact");
        check(budget->edges < static_cast<std::size_t>(tiers[t]) * tiers[t],
              "edge budget stays below the dense square");
    }
    check(!tierBudget(8).has_value() && !tierBudget(256).has_value() && !tierBudget(0).has_value(),
          "unknown tiers have no budget");
    check(!createRouter(8).ok && createRouter(8).error == AdmissionError::Tier, "createRouter(8) rejects");
    check(!createRouter(256).ok && createRouter(256).error == AdmissionError::Tier,
          "createRouter(256) rejects");

    const SparseState def = mustOk(createRouter(), "default tier creates");
    check(def.tier() == 16 && def.stopped() && def.revision() == 0 && def.edgeCount() == 0,
          "default router is tier 16, stopped, empty");

    for (const int tier : tiers) {
        SparseState state = mustOk(createRouter(tier), "createRouter per tier");
        std::vector<std::uint32_t> ids = fullRoster(state, tier);
        check(state.channels().size() == static_cast<std::size_t>(2 * tier), "full roster size");
        check(ids.front() == 1 && ids.back() == static_cast<std::uint32_t>(2 * tier),
              "ids are sequential serials");
        const SparseState before = state;
        expectReject(addChannel(state, ChannelKind::Input), AdmissionError::BudgetInputs, before,
                     "input budget overflow rejected");
        expectReject(addChannel(state, ChannelKind::Output), AdmissionError::BudgetOutputs, before,
                     "output budget overflow rejected");

        // Concentrated fill: first eight inputs to every output = tier * 8 edges.
        const std::vector<std::uint32_t> inputs(ids.begin(), ids.begin() + tier);
        const std::vector<std::uint32_t> outputs(ids.begin() + tier, ids.end());
        std::vector<SendRequest> requests;
        for (const std::uint32_t to : outputs)
            for (std::uint32_t i = 0; i < 8; ++i) requests.push_back(SendRequest{inputs[i], to, 0.0});
        const std::uint64_t revBefore = state.revision();
        state = mustOk(connectBatch(state, requests), "concentrated fill admitted");
        check(state.edgeCount() == state.budget().edges, "fill reaches the exact edge budget");
        check(state.revision() == revBefore + 1, "whole fill is one revision");
        expectReject(connect(state, inputs[8], outputs[0]), AdmissionError::BudgetEdges, state,
                     "next edge beyond the tier budget rejected");
    }
}

void fanInOverflowAtEachTier() {
    for (const int tier : {16, 32, 64, 128}) {
        SparseState state = mustOk(createRouter(tier), "fan-in: create");
        std::vector<std::uint32_t> ids = fullRoster(state, tier);
        const std::vector<std::uint32_t> inputs(ids.begin(), ids.begin() + tier);
        const std::vector<std::uint32_t> outputs(ids.begin() + tier, ids.end());
        for (std::uint32_t i = 0; i < 8; ++i) connectOk(state, inputs[i], outputs[0]);
        check(state.edgeCount() == 8, "output carries exactly fan-in sends");
        expectReject(connect(state, inputs[8], outputs[0]), AdmissionError::BudgetEdges, state,
                     "ninth send to one output rejected at every tier");
        // Freeing one send admits the ninth again.
        state = mustOk(disconnect(state, inputs[0], outputs[0]), "disconnect frees fan-in");
        connectOk(state, inputs[8], outputs[0]);

        // A batch whose last edge overflows fan-in applies nothing, not even
        // its valid first edge.
        SparseState partial = mustOk(createRouter(tier), "fan-in batch: create");
        std::vector<std::uint32_t> pids = fullRoster(partial, tier);
        const std::vector<std::uint32_t> pin(pids.begin(), pids.begin() + tier);
        const std::vector<std::uint32_t> pout(pids.begin() + tier, pids.end());
        for (std::uint32_t i = 0; i < 7; ++i) connectOk(partial, pin[i], pout[0]);
        const std::array<SendRequest, 2> batch{SendRequest{pin[7], pout[0], 0.0},
                                               SendRequest{pin[8], pout[0], 0.0}};
        const SparseState before = partial;
        expectReject(connectBatch(partial, batch), AdmissionError::BudgetEdges, before,
                     "fan-in overflow in a batch is atomic");
        check(partial.edgeCount() == 7, "valid first edge of a failed batch is not applied");
    }
}

void wholeBatchRejectionPreservesPreviousPlan() {
    SparseState state = mustOk(createRouter(16), "batch: create");
    const std::uint32_t a = addOk(state, ChannelKind::Input, "Mic");
    const std::uint32_t b = addOk(state, ChannelKind::Input, "Music");
    const std::uint32_t x = addOk(state, ChannelKind::Output, "Phones");
    const std::uint32_t y = addOk(state, ChannelKind::Output, "Stream");
    connectOk(state, a, x, -3.0);
    const SparseState before = state;

    const std::array<SendRequest, 2> duplicate{SendRequest{b, x, 0.0}, SendRequest{a, x, 0.0}};
    expectReject(connectBatch(before, duplicate), AdmissionError::DuplicateEdge, before,
                 "batch with a late duplicate rejected whole");
    const std::array<SendRequest, 2> dangling{SendRequest{b, x, 0.0}, SendRequest{99, x, 0.0}};
    expectReject(connectBatch(before, dangling), AdmissionError::UnknownChannel, before,
                 "batch with a late dangling endpoint rejected whole");
    const std::array<SendRequest, 2> badGain{SendRequest{b, x, 0.0}, SendRequest{b, y, 13.0}};
    expectReject(connectBatch(before, badGain), AdmissionError::Gain, before,
                 "batch with a late bad gain rejected whole");
    const std::array<SendRequest, 2> reversed{SendRequest{b, x, 0.0}, SendRequest{x, b, 0.0}};
    expectReject(connectBatch(before, reversed), AdmissionError::Direction, before,
                 "batch with a late reversed edge rejected whole");
    const std::array<SendRequest, 2> selfDuplicate{SendRequest{b, y, 0.0}, SendRequest{b, y, 0.0}};
    expectReject(connectBatch(before, selfDuplicate), AdmissionError::DuplicateEdge, before,
                 "duplicate inside one batch rejected whole");

    // A proposal larger than the remaining budget is refused up front.
    std::vector<SendRequest> oversized(128, SendRequest{b, x, 0.0});
    expectReject(connectBatch(before, oversized), AdmissionError::BudgetEdges, before,
                 "oversized proposal rejected before any edit");

    // A smaller valid batch still succeeds afterwards, as exactly one revision.
    const std::array<SendRequest, 2> valid{SendRequest{b, x, 0.0}, SendRequest{b, y, 0.0}};
    const AdmissionOutcome admitted = connectBatch(before, valid);
    const SparseState after = mustOk(admitted, "smaller valid batch admitted after rejections");
    check(after.revision() == before.revision() + 1, "valid batch advances revision once");
    check(after.edgeCount() == before.edgeCount() + 2, "valid batch applies both edges");
    check(before == state, "input state is never mutated by any admission");

    // Single connect is a one-edge batch.
    const AdmissionOutcome single = connect(before, b, y);
    check(single.ok && single.state.revision() == before.revision() + 1, "single connect: one revision");
    const AdmissionOutcome empty = connectBatch(before, std::span<const SendRequest>{});
    check(empty.ok && empty.state == before, "empty batch is a no-op success");
}

void duplicateAndDanglingRejectedAtomically() {
    SparseState state = mustOk(createRouter(16), "dup: create");
    const std::uint32_t a = addOk(state, ChannelKind::Input);
    const std::uint32_t b = addOk(state, ChannelKind::Input);
    const std::uint32_t x = addOk(state, ChannelKind::Output);
    const std::uint32_t y = addOk(state, ChannelKind::Output);
    connectOk(state, a, x, -3.0);
    const SparseState before = state;

    expectReject(connect(before, a, x), AdmissionError::DuplicateEdge, before, "duplicate edge rejected");
    expectReject(connect(before, 99, x), AdmissionError::UnknownChannel, before, "unknown source rejected");
    expectReject(connect(before, a, 99), AdmissionError::UnknownChannel, before, "unknown destination rejected");
    expectReject(connect(before, x, a), AdmissionError::Direction, before, "output-to-input rejected");
    expectReject(connect(before, a, a), AdmissionError::Direction, before, "self edge rejected");
    expectReject(connect(before, b, x, 13.0), AdmissionError::Gain, before, "gain above 12 rejected");
    expectReject(connect(before, b, x, -61.0), AdmissionError::Gain, before, "gain below -60 rejected");
    expectReject(connect(before, b, x, std::numeric_limits<double>::quiet_NaN()),
                 AdmissionError::Gain, before, "NaN gain rejected");
    expectReject(disconnect(before, a, 99), AdmissionError::UnknownEdge, before, "disconnect unknown rejected");
    expectReject(setEdge(before, a, 99, EdgePatch{.gain = -6.0}), AdmissionError::UnknownEdge, before,
                 "setEdge unknown rejected");
    expectReject(setEdge(before, a, x, EdgePatch{.gain = 13.0}), AdmissionError::Gain, before,
                 "setEdge bad gain rejected");

    // Range boundaries are admitted.
    connectOk(state, b, x, -60.0);
    connectOk(state, b, y, 12.0);
    check(state.edgeCount() == 3, "gain boundaries admitted");

    // A disconnect frees the pair for a fresh configuration.
    const SparseState withOne = before;
    const SparseState reopened = mustOk(disconnect(withOne, a, x), "disconnect succeeds");
    check(reopened.edgeCount() == 0, "disconnect removes the edge");
    const SparseState again = mustOk(connect(reopened, a, x, -3.0), "reconnect after disconnect");
    check(again.edgeCount() == 1 && again.revision() == withOne.revision() + 2,
          "reconnect advances by disconnect + connect");
    check(again.edges() == withOne.edges(), "reconnected edge matches the original");
}

void muteAndStopKeepEdges() {
    SparseState state = mustOk(createRouter(16), "gates: create");
    const std::uint32_t mic = addOk(state, ChannelKind::Input, "Mic");
    const std::uint32_t music = addOk(state, ChannelKind::Input, "Music");
    const std::uint32_t phones = addOk(state, ChannelKind::Output, "Phones");
    const std::uint32_t stream = addOk(state, ChannelKind::Output, "Stream");
    connectOk(state, mic, phones, 0.0);
    connectOk(state, mic, stream, -6.0);
    connectOk(state, music, phones, 0.0);

    // Starts stopped: configured routes exist, nothing is open.
    const Summary stoppedSummary = summarize(state);
    check(stoppedSummary.stopped && stoppedSummary.edges == 3 && stoppedSummary.open == 0,
          "stopped router reports configured but closed");
    state = mustOk(start(state), "start succeeds");
    const std::vector<GateLevel> running = levels(state);
    check(running.size() == 3 && running[0].reason == GateReason::Open &&
              running[1].reason == GateReason::Open && running[2].reason == GateReason::Open,
          "start opens every configured edge");
    check(approx(running[0].level, 1.0) && approx(running[1].level, std::pow(10.0, -6.0 / 20.0)),
          "open levels follow send gain only");

    const std::vector<Edge> edgesBefore = state.edges();
    const SparseState muted = mustOk(setMuted(state, mic, true), "mute input");
    check(muted.edges() == edgesBefore, "mute keeps every configured edge");
    check(summarize(muted).edges == 3 && summarize(muted).open == 1, "mute closes only its sends");
    const std::vector<GateLevel> mutedLevels = levels(muted);
    check(mutedLevels[0].reason == GateReason::Muted && mutedLevels[1].reason == GateReason::Muted &&
              mutedLevels[2].reason == GateReason::Open && mutedLevels[0].level == 0.0,
          "muted source gates its sends");
    check(levels(mustOk(setMuted(muted, mic, false), "unmute")) == running, "unmute restores levels");

    // Edge-level gates: -60 dB is sendOff, disabled is disconnected.
    SparseState edgeGated = mustOk(setEdge(state, music, phones, EdgePatch{.gain = -60.0}),
                                   "setEdge gain -60");
    check(levels(edgeGated)[2].reason == GateReason::SendOff, "gain -60 is sendOff");
    edgeGated = mustOk(setEdge(edgeGated, music, phones, EdgePatch{.enabled = false}), "setEdge disabled");
    check(levels(edgeGated)[2].reason == GateReason::Disconnected, "disabled edge is disconnected");
    check(edgeGated.edges().size() == 3, "edge gating keeps the configured edge");

    const SparseState busMuted = mustOk(setMuted(state, phones, true), "mute output");
    const std::vector<GateLevel> busLevels = levels(busMuted);
    check(busLevels[0].reason == GateReason::BusMuted && busLevels[2].reason == GateReason::BusMuted &&
              busLevels[1].reason == GateReason::Open,
          "muted destination gates only its sends");
    expectReject(setMuted(state, 99, true), AdmissionError::UnknownChannel, state, "mute unknown rejected");

    // Stop is orthogonal to topology and idempotent; start restores exactly.
    const SparseState stopped = mustOk(stop(state), "stop succeeds");
    check(stopped.edges() == edgesBefore, "stop keeps every configured edge");
    check(summarize(stopped).open == 0 && summarize(stopped).edges == 3, "stop closes everything");
    check(levels(stopped)[0].reason == GateReason::Stopped, "stop reason dominates");
    check(stop(stopped).state == stopped, "stop is idempotent");
    const SparseState restarted = mustOk(start(stopped), "start after stop");
    check(levels(restarted) == running, "start restores the previous gates exactly");
    check(start(restarted).state == restarted, "start is idempotent");
}

void stableIdsSurviveRenameAndReorder() {
    SparseState state = mustOk(createRouter(16), "ids: create");
    const std::uint32_t mic = addOk(state, ChannelKind::Input, "Mic 1");
    const std::uint32_t music = addOk(state, ChannelKind::Input, "Music");
    const std::uint32_t phones = addOk(state, ChannelKind::Output, "Headphones");
    check(mic == 1 && music == 2 && phones == 3, "ids are creation serials");
    connectOk(state, mic, phones);
    const SparseState before = state;
    const std::vector<Edge> edgesBefore = state.edges();

    const std::array<std::uint32_t, 3> order{phones, mic, music};
    SparseState reordered = mustOk(reorderChannels(state, order), "reorder succeeds");
    check(reordered.display() == std::vector<std::uint32_t>({phones, mic, music}), "display order applied");
    check(reordered.channels()[0].id == mic && reordered.channels()[1].id == music &&
              reordered.channels()[2].id == phones,
          "channel identity does not follow display order");
    check(reordered.edges() == edgesBefore, "reorder keeps configured edges");

    const SparseState renamed = mustOk(renameChannel(reordered, mic, "Guest mic"), "rename succeeds");
    check(renamed.channels()[0].label == "Guest mic" && renamed.channels()[0].id == mic,
          "rename changes only the label");
    ChannelPatch patch;
    patch.label = "Player";
    patch.binding = "synthetic:player-2";
    const SparseState reassigned = mustOk(reassignChannel(renamed, music, patch), "reassign succeeds");
    check(reassigned.channels()[1].binding == "synthetic:player-2" &&
              reassigned.channels()[1].label == "Player" && reassigned.channels()[1].id == music,
          "reassign changes label and binding, not identity");
    check(reassigned.edges() == edgesBefore && reassigned.revision() == before.revision() + 3,
          "identity edits keep edges and advance one revision each");

    ChannelPatch tooLong;
    tooLong.binding = std::string(261, 'x');
    expectReject(reassignChannel(reassigned, music, tooLong), AdmissionError::Binding, reassigned,
                 "overlong binding rejected");
    expectReject(reorderChannels(reassigned, std::array<std::uint32_t, 2>{mic, music}),
                 AdmissionError::Order, reassigned, "incomplete order rejected");
    expectReject(reorderChannels(reassigned, std::array<std::uint32_t, 3>{mic, mic, phones}),
                 AdmissionError::Order, reassigned, "duplicated order rejected");

    // Removal retires the id; the next channel never reuses it.
    const SparseState removed = mustOk(removeChannel(reassigned, phones), "remove output");
    check(removed.retired() == std::vector<std::uint32_t>{phones}, "removal retires its id");
    check(removed.edgeCount() == 0, "removal clears incident edges");
    const SparseState added = mustOk(addChannel(removed, ChannelKind::Output, "Chat"), "add after removal");
    check(added.channels().back().id == 4 && added.channels().back().id != phones,
          "serial only grows; retired ids are not reused");
    expectReject(removeChannel(added, phones), AdmissionError::UnknownChannel, added, "retired id is gone");
}

void staleReceiptRejected() {
    SparseState state = mustOk(createRouter(16), "receipt: create");
    const std::uint32_t a = addOk(state, ChannelKind::Input);
    const std::uint32_t b = addOk(state, ChannelKind::Input);
    const std::uint32_t x = addOk(state, ChannelKind::Output);
    const AdmissionOutcome first = connect(state, a, x);
    state = mustOk(first, "first admission");
    const Receipt receipt1 = first.receipt;
    check(isCurrentReceipt(state, receipt1) && receipt1.revision == state.revision() &&
              receipt1.edgeCount == 1,
          "receipt binds the admitted plan");

    const AdmissionOutcome second = connect(state, b, x);
    state = mustOk(second, "second admission advances the plan");
    const SparseState before = state;
    const std::array<SendRequest, 1> batch{SendRequest{a, x, 0.0}}; // Would be a duplicate anyway.
    expectReject(connectBatch(before, batch, receipt1), AdmissionError::StaleReceipt, before,
                 "stale receipt rejected before any validation or mutation");
    check(before.edgeCount() == 2, "stale receipt cannot advance the plan");

    // A current receipt admits; a tampered one does not.
    const std::uint32_t c = addOk(state, ChannelKind::Input);
    const std::uint32_t y = addOk(state, ChannelKind::Output);
    const SparseState ready = state;
    const AdmissionOutcome guarded = connectBatch(ready, std::array<SendRequest, 1>{SendRequest{c, y, 0.0}},
                                                  detail::receiptFor(ready));
    check(guarded.ok && guarded.state.edgeCount() == 3, "current receipt admits the batch");
    Receipt tampered = detail::receiptFor(ready);
    ++tampered.edgeCount;
    expectReject(connectBatch(ready, std::array<SendRequest, 1>{SendRequest{c, y, 0.0}}, tampered),
                 AdmissionError::StaleReceipt, ready, "receipt with wrong edge count rejected");
    Receipt wrongTier = detail::receiptFor(ready);
    wrongTier.tier = 32;
    expectReject(connectBatch(ready, std::array<SendRequest, 1>{SendRequest{c, y, 0.0}}, wrongTier),
                 AdmissionError::StaleReceipt, ready, "receipt from another tier rejected");

    // A failure returns a receipt bound to the unchanged input, not a new plan.
    const AdmissionOutcome failed = connect(ready, c, y, 99.0);
    check(!failed.ok && failed.receipt == detail::receiptFor(ready),
          "failed admission receipt stays on the previous revision");
}

void removalBoundsRetiredLog() {
    SparseState state = mustOk(createRouter(16), "retired: create");
    const std::uint32_t input = addOk(state, ChannelKind::Input);
    for (int i = 0; i < 40; ++i) {
        const std::uint32_t output = addOk(state, ChannelKind::Output);
        connectOk(state, input, output);
        state = mustOk(removeChannel(state, output), "repeated removal");
        check(state.retired().size() <= state.budget().inputs + state.budget().outputs,
              "retired log stays within one full roster");
        check(state.edgeCount() == 0, "removal clears the incident edge each time");
    }
    check(state.nextSerial() == 42, "serial never rewinds through removals");
    const std::uint32_t next = addOk(state, ChannelKind::Output);
    check(next == 42, "next channel takes the next serial");
    connectOk(state, input, next); // Fan-in was freed by every removal.
}

void singleAndBatchAgreeOnEdges() {
    const std::array<SendRequest, 3> requests{SendRequest{1, 4, -6.0}, SendRequest{2, 4, 0.0},
                                              SendRequest{1, 5, -12.0}};
    auto build = [&] {
        SparseState state = mustOk(createRouter(16), "agree: create");
        addOk(state, ChannelKind::Input);
        addOk(state, ChannelKind::Input);
        addOk(state, ChannelKind::Output);
        addOk(state, ChannelKind::Output);
        addOk(state, ChannelKind::Output);
        return state;
    };
    SparseState singly = build();
    for (const SendRequest& request : requests) connectOk(singly, request.from, request.to, request.gain);
    const SparseState batched = mustOk(connectBatch(build(), requests), "batch agrees");
    check(batched.edges() == singly.edges(), "batch and single edits produce the same edge table");
    check(batched.edgeCount() == singly.edgeCount(), "edge counts agree");
    check(batched.revision() == singly.revision() - 2, "batch is one revision, singles are three");
    check(batched.edges()[0].gain == -6.0 && batched.edges()[0].enabled, "batch preserves gain and enabled");
}

} // namespace

int main() {
    budgetsExactAtAllTiers();
    fanInOverflowAtEachTier();
    wholeBatchRejectionPreservesPreviousPlan();
    duplicateAndDanglingRejectedAtomically();
    muteAndStopKeepEdges();
    stableIdsSurviveRenameAndReorder();
    staleReceiptRejected();
    removalBoundsRetiredLog();
    singleAndBatchAgreeOnEdges();
    std::cout << "Sparse admission passed (device-free, tiers 16/32/64/128)\n";
    return 0;
}
