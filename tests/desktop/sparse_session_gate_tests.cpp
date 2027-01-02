// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::sparse_gate::SessionGate.
// Device-free, offline, synthetic signals only. Not a production check.
#include "audio/sparse_session_gate.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {
using namespace fw;
using namespace fw::sparse_exec;
using namespace fw::sparse_gate;

void check(bool ok, const char* message) {
    if (!ok) { std::cerr << "Failed: " << message << '\n'; std::exit(1); }
}
SparseState mustOk(const AdmissionOutcome& o, const char* m) { check(o.ok, m); return o.state; }
std::uint32_t addOk(SparseState& s, ChannelKind k) {
    AdmissionOutcome o = addChannel(s, k); s = mustOk(o, "addChannel"); return s.channels().back().id;
}
void connectOk(SparseState& s, std::uint32_t f, std::uint32_t t, double g = 0.0) {
    s = mustOk(connect(s, f, t, g), "connect");
}
Executor::Ticket mustSubmit(SessionGate& g, const SparseState& s, const char* m) {
    // The single owner assigns the next strictly greater version.
    SubmitResult r = g.submitTrusted(s, g.highestControlVersion() + 1);
    check(r.ok && r.ticket && g.authorized() && g.currentTicket() == r.ticket &&
          r.controlVersion == g.highestControlVersion(), m);
    return *r.ticket;
}
// A state admission builds fine but Executor rejects: its TierBudget
// does not match the budget for its tier. Used to exercise the
// gate's invalid-plan path with a real install failure.
SparseState invalidPlanState(SparseState& base, std::uint32_t& inId, std::uint32_t& outId) {
    SparseState s(TierBudget{32, 16, 16, 128, 8, 4}); // tier 32 budget is 32/32/256
    inId = addOk(s, ChannelKind::Input);
    outId = addOk(s, ChannelKind::Output);
    connectOk(s, inId, outId, 0.0);
    s = mustOk(start(s), "invalid-plan start");
    (void)base;
    return s;
}
std::vector<Frame> signal(std::uint32_t idx, std::size_t frames) {
    std::vector<Frame> b(frames);
    for (std::size_t f = 0; f < frames; ++f) {
        b[f].l = static_cast<float>(0.13 * std::sin(0.31 * static_cast<double>(f) + idx));
        b[f].r = static_cast<float>(0.11 * std::cos(0.47 * static_cast<double>(f) + idx * 0.7f));
    }
    return b;
}
struct Blocks {
    std::vector<std::unique_ptr<std::vector<Frame>>> in, out;
    std::vector<ConstChannelBlock> inputs;
    std::vector<ChannelBlock> outputs;
};
Blocks makeBlocks(const std::vector<std::uint32_t>& inIds, const std::vector<std::uint32_t>& outIds,
                  std::size_t frames, bool loud = false) {
    Blocks b;
    for (std::size_t i = 0; i < inIds.size(); ++i) {
        b.in.push_back(std::make_unique<std::vector<Frame>>(signal(static_cast<std::uint32_t>(i), frames)));
        b.inputs.push_back(ConstChannelBlock{inIds[i], *b.in.back()});
    }
    for (auto id : outIds) {
        b.out.push_back(std::make_unique<std::vector<Frame>>(frames, loud ? Frame{7.f, -7.f} : Frame{}));
        b.outputs.push_back(ChannelBlock{id, *b.out.back()});
    }
    return b;
}
void checkRejected(SessionGate& g, const Executor::Ticket& t, Blocks& b, const char* m) {
    std::vector<std::vector<Frame>> before;
    for (auto& blk : b.outputs) before.emplace_back(blk.frames.begin(), blk.frames.end());
    check(!g.process(t, b.inputs, b.outputs), m);
    for (std::size_t j = 0; j < before.size(); ++j)
        check(std::memcmp(b.outputs[j].frames.data(), before[j].data(),
                          before[j].size() * sizeof(Frame)) == 0, "rejected process byte-identical");
}
void checkAllZero(Blocks& b) {
    for (auto& s : b.out) for (auto& fr : *s) check(fr.l == 0.f && fr.r == 0.f, "output is zero");
}
void checkDense(SessionGate& g, const Executor::Ticket& t, const SparseState& state, Blocks& b,
                const std::vector<std::uint32_t>& inIds, const std::vector<std::uint32_t>& outIds) {
    check(g.process(t, b.inputs, b.outputs), "gate process accepts current ticket");
    // Simpler exact check: rebuild dense reference independently.
    std::vector<std::vector<Frame>> expected(outIds.size());
    for (std::size_t j = 0; j < outIds.size(); ++j) expected[j].assign(b.out[j]->size(), Frame{});
    for (const GateLevel& lvl : levels(state)) {
        if (!lvl.open) continue;
        std::size_t ii = 0, jj = 0;
        for (std::size_t k = 0; k < inIds.size(); ++k) if (inIds[k] == lvl.from) ii = k;
        for (std::size_t k = 0; k < outIds.size(); ++k) if (outIds[k] == lvl.to) jj = k;
        double gain = 0; for (auto& e : state.edges()) if (e.from == lvl.from && e.to == lvl.to) gain = e.gain;
        Frame gf{static_cast<float>(std::pow(10.0, gain / 20.0)), static_cast<float>(std::pow(10.0, gain / 20.0))};
        for (std::size_t f = 0; f < b.in[ii]->size(); ++f) expected[jj][f].add((*b.in[ii])[f], gf);
    }
    for (std::size_t j = 0; j < outIds.size(); ++j)
        for (std::size_t f = 0; f < expected[j].size(); ++f)
            check((*b.out[j])[f].l == expected[j][f].l && (*b.out[j])[f].r == expected[j][f].r,
                  "gate output matches dense reference bit-for-bit");
}
struct Roster {
    SparseState state; std::vector<std::uint32_t> in, out;
    Roster(int tier, std::size_t ni, std::size_t no) : state(mustOk(createRouter(tier), "router")) {
        for (std::size_t i = 0; i < ni; ++i) in.push_back(addOk(state, ChannelKind::Input));
        for (std::size_t j = 0; j < no; ++j) out.push_back(addOk(state, ChannelKind::Output));
    }
};

void normalAnd8x8() {
    Roster r(16, 2, 2); connectOk(r.state, r.in[0], r.out[0], -6.0); connectOk(r.state, r.in[1], r.out[0], 3.0);
    connectOk(r.state, r.in[0], r.out[1], 0.0);
    r.state = mustOk(start(r.state), "start");
    SessionGate gate; check(!gate.authorized() && gate.highestControlVersion() == 0 && !gate.savedState(), "initially unauthorised");
    auto t = mustSubmit(gate, r.state, "first submit");
    check(gate.highestControlVersion() == 1 && gate.savedState() && *gate.savedState() == r.state, "saved verbatim");
    Blocks b = makeBlocks(r.in, r.out, 16, true); checkDense(gate, t, r.state, b, r.in, r.out);

    // 8x8 baseline: every input to every output (fan-in 8), varied gains.
    Roster f(16, 8, 8);
    for (auto to : f.out) for (std::size_t i = 0; i < 8; ++i)
        connectOk(f.state, f.in[i], to, -12.0 + 2.0 * static_cast<double>(i % 7));
    f.state = mustOk(start(f.state), "8x8 start"); check(f.state.edgeCount() == 64, "8x8 has 64 edges");
    SessionGate g2; auto t2 = mustSubmit(g2, f.state, "8x8 submit");
    Blocks b2 = makeBlocks(f.in, f.out, 8, true); checkDense(g2, t2, f.state, b2, f.in, f.out);
}

void revocationAndReauthorisation() {
    Roster r(16, 1, 1); connectOk(r.state, r.in[0], r.out[0], 0.0);
    r.state = mustOk(start(r.state), "start");
    SessionGate gate; auto old = mustSubmit(gate, r.state, "initial");
    Blocks b = makeBlocks(r.in, r.out, 4, true); check(gate.process(old, b.inputs, b.outputs), "old ticket works before change");
    // Trusted stop proposal: revokes immediately, installs zero-edge plan.
    SparseState stopped = mustOk(stop(r.state), "stop");
    SubmitResult rs = gate.submitTrusted(stopped, gate.highestControlVersion() + 1);
    check(rs.ok && rs.ticket && *rs.ticket != old, "stop issues a new ticket");
    check(gate.savedState() && gate.savedState()->stopped(), "stop saved verbatim, not auto-unstopped");
    checkRejected(gate, old, b, "revoked old ticket rejected untouched");
    Blocks zb = makeBlocks(r.in, r.out, 4, true);
    check(gate.process(*rs.ticket, zb.inputs, zb.outputs), "stopped ticket processes"); checkAllZero(zb);
    // Trusted mute proposal likewise.
    SparseState muted = mustOk(setMuted(r.state, r.in[0], true), "mute");
    SubmitResult rm = gate.submitTrusted(muted, gate.highestControlVersion() + 1);
    check(rm.ok && rm.ticket && *rm.ticket != *rs.ticket && *rm.ticket != old, "mute issues new ticket");
    check(gate.savedState() && !gate.savedState()->channels().empty(), "mute saved");
    checkRejected(gate, *rs.ticket, zb, "pre-mute ticket rejected");
    // Restore by unmuting the current saved state (a forward revision,
    // not a replay of the older r.state).
    SparseState unmuted = mustOk(setMuted(muted, r.in[0], false), "unmute");
    auto restored = mustSubmit(gate, unmuted, "restore running");
    check(restored != old && restored != *rm.ticket, "restore issues fresh ticket");
    Blocks rb = makeBlocks(r.in, r.out, 4); check(gate.process(restored, rb.inputs, rb.outputs), "restored ticket works");
    check(rb.out[0]->front().l != 0.f || rb.out[0]->front().r != 0.f, "restored output is live");
}

void rosterChangeRequiresNewTicket() {
    Roster r(16, 1, 1); connectOk(r.state, r.in[0], r.out[0]);
    r.state = mustOk(start(r.state), "start");
    SessionGate gate; auto old = mustSubmit(gate, r.state, "initial");
    SparseState grown = r.state;
    std::uint32_t extra = addOk(grown, ChannelKind::Input);
    connectOk(grown, extra, r.out[0], -3.0);
    auto next = mustSubmit(gate, grown, "roster growth");
    check(next != old && gate.savedState() && gate.savedState()->channels().size() == 3, "new roster saved");
    Blocks b = makeBlocks(grown.channels().size() ? [&]{ std::vector<std::uint32_t> ids; for (auto& c: grown.channels()) if (c.kind==ChannelKind::Input) ids.push_back(c.id); return ids; }() : std::vector<std::uint32_t>{}, r.out, 4);
    checkRejected(gate, old, b, "pre-growth ticket rejected");
    check(gate.process(next, b.inputs, b.outputs), "new roster ticket works");
}

void failureRecoveryAndForeign() {
    Roster r(16, 1, 1); connectOk(r.state, r.in[0], r.out[0]);
    r.state = mustOk(start(r.state), "start");
    SessionGate gate; auto good = mustSubmit(gate, r.state, "initial"); // version 1
    SparseState savedCopy = *gate.savedState();
    Blocks dead = makeBlocks(r.in, r.out, 2, true);

    // A newer trusted command (version 2) whose plan Executor rejects.
    // The high-water mark advances even though install fails, the old
    // ticket is revoked, and the saved state survives verbatim.
    std::uint32_t badIn = 0, badOut = 0;
    SparseState bad = invalidPlanState(r.state, badIn, badOut);
    check(bad.revision() >= savedCopy.revision(), "invalid proposal is not a data-revision replay");
    SubmitResult rf = gate.submitTrusted(bad, 2);
    check(!rf.ok && rf.error == GateError::invalid_plan && !gate.authorized() && !rf.ticket &&
          gate.highestControlVersion() == 2 && rf.highestControlVersion == 2,
          "high-version invalid plan fails closed and consumes its version");
    check(gate.savedState() && *gate.savedState() == savedCopy, "saved config preserved on failure");
    checkRejected(gate, good, dead, "old ticket dead after failed high-version proposal");

    // Duplicate of the failed version and every older version are stale:
    // resubmitting the saved (or any) state under them grants no ticket.
    SubmitResult dup = gate.submitTrusted(savedCopy, 2);
    check(!dup.ok && dup.error == GateError::stale_control && !gate.authorized() && !dup.ticket &&
          gate.highestControlVersion() == 2, "duplicate of failed version is stale, not recovery");
    SubmitResult oldVer = gate.submitTrusted(savedCopy, 1);
    check(!oldVer.ok && oldVer.error == GateError::stale_control && gate.highestControlVersion() == 2,
          "older version is stale even for the saved state");
    checkRejected(gate, good, dead, "stale resubmissions grant no ticket");

    // Recovery is a new command: re-approve the saved state with a
    // strictly higher version. Fresh ticket; saved state plays again.
    auto recovered = mustSubmit(gate, savedCopy, "recovery from saved state"); // version 3
    check(recovered != good, "recovery issues a new ticket");
    Blocks b = makeBlocks(r.in, r.out, 4); check(gate.process(recovered, b.inputs, b.outputs), "recovered ticket works");
    // Foreign / forged / default tickets never reach output.
    SessionGate other; auto foreign = mustSubmit(other, savedCopy, "other gate");
    checkRejected(gate, foreign, b, "foreign ticket rejected");
    Executor::Ticket forged = recovered; forged.generation += 1;
    checkRejected(gate, forged, b, "forged generation rejected");
    checkRejected(gate, Executor::Ticket{}, b, "default ticket rejected");
    // Unknown source: rejected, no revocation, no high-water movement.
    // A version 99 presented under an unknown source must not poison
    // the mark: the next trusted version (4, not 100) still works.
    auto hwBefore = gate.highestControlVersion();
    SubmitResult ru = gate.submitTrusted(savedCopy, 99, static_cast<ControlSource>(99));
    check(!ru.ok && ru.error == GateError::unknown_source && gate.authorized() &&
          gate.highestControlVersion() == hwBefore, "unknown source rejected without revoking or moving high-water");
    Blocks ub = makeBlocks(r.in, r.out, 2);
    check(gate.process(recovered, ub.inputs, ub.outputs), "current ticket survives unknown-source attempt");
    auto afterUnknown = mustSubmit(gate, savedCopy, "trusted version below unknown-source 99 still works");
    check(afterUnknown != recovered, "post-unknown-source re-approval issues a new ticket");
}

void staleDuplicateRevokesWithoutGranting() {
    Roster r(16, 1, 1); connectOk(r.state, r.in[0], r.out[0]);
    r.state = mustOk(start(r.state), "start");
    SessionGate gate; auto good = mustSubmit(gate, r.state, "initial"); // version 1
    SparseState savedCopy = *gate.savedState();
    Blocks b = makeBlocks(r.in, r.out, 4, true);
    check(gate.process(good, b.inputs, b.outputs), "good ticket works before duplicate");
    // Duplicate command (same version, same state): rejected, grants
    // nothing, and -- as with every trusted-source attempt -- revokes
    // the current ticket fail-closed.
    SubmitResult dup = gate.submitTrusted(savedCopy, 1);
    check(!dup.ok && dup.error == GateError::stale_control && !gate.authorized() && !dup.ticket &&
          gate.highestControlVersion() == 1 && gate.savedState() && *gate.savedState() == savedCopy,
          "duplicate version rejected without granting or moving high-water");
    checkRejected(gate, good, b, "old ticket dead after duplicate attempt");
    // A different valid state under a stale version is likewise not installed.
    SparseState muted = mustOk(setMuted(r.state, r.in[0], true), "mute");
    SubmitResult staleMuted = gate.submitTrusted(muted, 1);
    check(!staleMuted.ok && staleMuted.error == GateError::stale_control &&
          gate.savedState() && *gate.savedState() == savedCopy, "stale version cannot install a new state");
    // Recovery with a new version installs it; the gate never lifts
    // the mute implicitly.
    auto m = mustSubmit(gate, muted, "mute under new version");
    check(gate.savedState() && gate.savedState()->channels()[0].muted, "mute saved verbatim");
    Blocks zb = makeBlocks(r.in, r.out, 4, true);
    check(gate.process(m, zb.inputs, zb.outputs), "muted ticket processes"); checkAllZero(zb);
}

void recoveryPreservesMuteAndStop() {
    Roster r(16, 1, 1); connectOk(r.state, r.in[0], r.out[0]);
    r.state = mustOk(start(r.state), "start");
    SessionGate gate; mustSubmit(gate, r.state, "initial");
    // Save a stopped state, then fail a higher-version command.
    SparseState stopped = mustOk(stop(r.state), "stop");
    auto stopTicket = mustSubmit(gate, stopped, "stop saved");
    SparseState stoppedCopy = *gate.savedState();
    std::uint32_t badIn = 0, badOut = 0;
    SparseState bad = invalidPlanState(r.state, badIn, badOut);
    check(!gate.submitTrusted(bad, gate.highestControlVersion() + 1).ok, "high-version failure after stop");
    Blocks deadStop = makeBlocks(r.in, r.out, 2, true);
    checkRejected(gate, stopTicket, deadStop, "stop ticket dead after failure");
    // Re-approving the saved state under a new version restores the
    // stopped plan verbatim: still stopped, still silent.
    auto recovered = mustSubmit(gate, stoppedCopy, "re-approve saved stopped state");
    check(recovered != stopTicket && gate.savedState() && *gate.savedState() == stoppedCopy &&
          gate.savedState()->stopped(), "recovery re-approves stopped state verbatim");
    Blocks zb = makeBlocks(r.in, r.out, 4, true);
    check(gate.process(recovered, zb.inputs, zb.outputs), "recovered stopped ticket processes"); checkAllZero(zb);
}

void dataRevisionIsNotAuthorization() {
    // Permission (controlVersion) and data revision are separate: a
    // higher controlVersion may explicitly re-approve a lower
    // data-revision state; the same state under a stale version may not.
    Roster r(16, 1, 1); connectOk(r.state, r.in[0], r.out[0]);
    r.state = mustOk(start(r.state), "start");
    SessionGate gate; mustSubmit(gate, r.state, "initial");
    Roster fresh(16, 1, 1); // Lower data revision than the saved state.
    check(fresh.state.revision() < gate.savedState()->revision(), "fresh roster has lower data revision");
    auto rolled = mustSubmit(gate, fresh.state, "lower data revision under new control version");
    check(gate.savedState() && *gate.savedState() == fresh.state, "explicit new command may re-approve lower data revision");
    Blocks zb = makeBlocks(fresh.in, fresh.out, 4, true);
    check(gate.process(rolled, zb.inputs, zb.outputs), "rolled-back ticket processes"); checkAllZero(zb);
    // The same fresh state under the now-stale version grants nothing.
    SubmitResult stale = gate.submitTrusted(fresh.state, gate.highestControlVersion());
    check(!stale.ok && stale.error == GateError::stale_control && !gate.authorized(),
          "same state under stale control version rejected");
}

void zeroVersionIsNeverAnEpoch() {
    // The 8x8 plan is the current production shape; a zero/unset
    // control version must not install on a fresh gate or re-authorise
    // an existing plan.
    Roster r(16, 8, 8);
    for (auto to : r.out)
        for (std::size_t i = 0; i < 8; ++i)
            connectOk(r.state, r.in[i], to, -6.0 + 1.0 * static_cast<double>(i % 4));
    r.state = mustOk(start(r.state), "zero-version 8x8 start");

    SessionGate fresh;
    SubmitResult z = fresh.submitTrusted(r.state, 0);
    check(!z.ok && z.error == GateError::stale_control && !z.ticket &&
          !fresh.authorized() && fresh.highestControlVersion() == 0 && !fresh.savedState(),
          "zero control version rejected on fresh gate without installing");
    auto first = mustSubmit(fresh, r.state, "first accepted 8x8 version is 1");
    check(fresh.savedState() && *fresh.savedState() == r.state,
          "8x8 saved verbatim under first accepted version");
    Blocks live = makeBlocks(r.in, r.out, 4, true);
    checkDense(fresh, first, r.state, live, r.in, r.out);

    SubmitResult staleZero = fresh.submitTrusted(r.state, 0);
    check(!staleZero.ok && staleZero.error == GateError::stale_control && !staleZero.ticket &&
          !fresh.authorized() && fresh.highestControlVersion() == 1 &&
          fresh.savedState() && *fresh.savedState() == r.state,
          "zero control version is stale on a bound 8x8 gate and preserves saved plan");
    Blocks dead = makeBlocks(r.in, r.out, 4, true);
    checkRejected(fresh, first, dead, "old 8x8 ticket dead after zero-version proposal");

    auto recovered = mustSubmit(fresh, *fresh.savedState(), "recovery 8x8 under version 2");
    Blocks rb = makeBlocks(r.in, r.out, 4, true);
    checkDense(fresh, recovered, r.state, rb, r.in, r.out);
}

void highWaterSurvivesInvalidPlan() {
    Roster r(16, 1, 1); connectOk(r.state, r.in[0], r.out[0]); r.state = mustOk(start(r.state), "start");
    SessionGate gate; mustSubmit(gate, r.state, "initial");
    std::uint32_t badIn = 0, badOut = 0;
    SparseState bad = invalidPlanState(r.state, badIn, badOut);
    check(!gate.submitTrusted(bad, 2).ok && gate.highestControlVersion() == 2,
          "invalid plan advances high-water");
    check(!gate.submitTrusted(r.state, 2).ok && gate.highestControlVersion() == 2,
          "duplicate after invalid plan is stale, high-water unchanged");
    check(!gate.submitTrusted(r.state, 1).ok && gate.highestControlVersion() == 2,
          "older version after invalid plan is stale, high-water unchanged");
    auto recovered = mustSubmit(gate, *gate.savedState(), "recovery under new version");
    check(gate.highestControlVersion() == 3, "recovery advances high-water only via new version");
    Blocks b = makeBlocks(r.in, r.out, 4);
    check(gate.process(recovered, b.inputs, b.outputs), "recovered ticket works");
}
} // namespace
int main() {
    normalAnd8x8(); revocationAndReauthorisation(); rosterChangeRequiresNewTicket();
    failureRecoveryAndForeign(); staleDuplicateRevokesWithoutGranting();
    recoveryPreservesMuteAndStop(); dataRevisionIsNotAuthorization();
    zeroVersionIsNeverAnEpoch();
    highWaterSurvivesInvalidPlan();
    std::cout << "sparse_session_gate_tests: all checks passed\n";
    return 0;
}
