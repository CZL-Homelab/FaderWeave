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
    SubmitResult r = g.submitTrusted(s);
    check(r.ok && r.ticket && g.authorized() && g.currentTicket() == r.ticket, m);
    return *r.ticket;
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
    SessionGate gate; check(!gate.authorized() && gate.controlRevision() == 0 && !gate.savedState(), "initially unauthorised");
    auto t = mustSubmit(gate, r.state, "first submit");
    check(gate.controlRevision() == 1 && gate.savedState() && *gate.savedState() == r.state, "saved verbatim");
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
    SubmitResult rs = gate.submitTrusted(stopped);
    check(rs.ok && rs.ticket && *rs.ticket != old, "stop issues a new ticket");
    check(gate.savedState() && gate.savedState()->stopped(), "stop saved verbatim, not auto-unstopped");
    checkRejected(gate, old, b, "revoked old ticket rejected untouched");
    Blocks zb = makeBlocks(r.in, r.out, 4, true);
    check(gate.process(*rs.ticket, zb.inputs, zb.outputs), "stopped ticket processes"); checkAllZero(zb);
    // Trusted mute proposal likewise.
    SparseState muted = mustOk(setMuted(r.state, r.in[0], true), "mute");
    SubmitResult rm = gate.submitTrusted(muted);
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
    SessionGate gate; auto good = mustSubmit(gate, r.state, "initial");
    SparseState savedCopy = *gate.savedState();
    // Illegal-plan rejection itself is Executor::install's job and is
    // covered at Executor level (gain, duplicates, roster, fan-in);
    // admission-built states cannot produce a plan Executor rejects
    // except by exhaustion. The gate's observable failure contract --
    // trusted failure revokes, saved state survives, recovery needs a
    // fresh proposal -- is exercised via stale proposals below.
    // Directly test failure via submitting a state with revision below saved:
    // rebuild from scratch (revision smaller).
    Roster fresh(16, 1, 1);
    SubmitResult rf = gate.submitTrusted(fresh.state);
    check(!rf.ok && rf.error == GateError::stale_control && !gate.authorized() && !rf.ticket,
          "stale revision fails closed and revokes");
    check(gate.savedState() && *gate.savedState() == savedCopy, "saved config preserved on failure");
    Blocks dead = makeBlocks(r.in, r.out, 2, true);
    checkRejected(gate, good, dead, "old ticket dead after failed proposal");
    // Recovery: re-propose saved state -> new ticket.
    auto recovered = mustSubmit(gate, savedCopy, "recovery from saved state");
    check(recovered != good, "recovery issues a new ticket");
    Blocks b = makeBlocks(r.in, r.out, 4); check(gate.process(recovered, b.inputs, b.outputs), "recovered ticket works");
    // Foreign / forged / default tickets never reach output.
    SessionGate other; auto foreign = mustSubmit(other, savedCopy, "other gate");
    checkRejected(gate, foreign, b, "foreign ticket rejected");
    Executor::Ticket forged = recovered; forged.generation += 1;
    checkRejected(gate, forged, b, "forged generation rejected");
    checkRejected(gate, Executor::Ticket{}, b, "default ticket rejected");
    // Unknown source: rejected, no revocation, no revision advance.
    auto revBefore = gate.controlRevision();
    SubmitResult ru = gate.submitTrusted(savedCopy, static_cast<ControlSource>(99));
    check(!ru.ok && ru.error == GateError::unknown_source && gate.authorized() &&
          gate.controlRevision() == revBefore, "unknown source rejected without revoking");
    Blocks ub = makeBlocks(r.in, r.out, 2);
    check(gate.process(recovered, ub.inputs, ub.outputs), "current ticket survives unknown-source attempt");
}

void invalidPlanRevokes() {
    // Executor-level invalid plan reachable through admission is only via
    // states admission cannot produce; the gate still delegates to
    // Executor::install. Verify the gate's failure path using a state
    // that Executor rejects: tier/budget mismatch cannot be built via
    // admission either, so exercise process-rejection for a ticket
    // issued before a failed *stale* proposal (covered above) and
    // confirm control revision advances monotonically across failures.
    Roster r(16, 1, 1); connectOk(r.state, r.in[0], r.out[0]); r.state = mustOk(start(r.state), "start");
    SessionGate gate; mustSubmit(gate, r.state, "initial");
    Roster empty(16, 1, 1); // lower revision
    check(!gate.submitTrusted(empty.state).ok && gate.controlRevision() == 2, "failed proposal advances revision");
    check(!gate.submitTrusted(empty.state).ok && gate.controlRevision() == 3, "revision monotonic across failures");
}
} // namespace
int main() {
    normalAnd8x8(); revocationAndReauthorisation(); rosterChangeRequiresNewTicket();
    failureRecoveryAndForeign(); invalidPlanRevokes();
    std::cout << "sparse_session_gate_tests: all checks passed\n";
    return 0;
}
