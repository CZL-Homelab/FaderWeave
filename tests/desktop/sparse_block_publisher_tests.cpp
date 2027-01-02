// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::sparse_publish::BlockPublisher.
// Device-free, offline, synthetic signals only. Not a production check.
// Built by the portable native CTest target; can also be compiled
// directly with g++ -std=c++20 -I apps/native.
#include "audio/sparse_block_publisher.hpp"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace {
using namespace fw;
using namespace fw::sparse_exec;
using namespace fw::sparse_gate;
using namespace fw::sparse_publish;

void check(bool ok, const char* message) {
    if (!ok) { std::cerr << "Failed: " << message << '\n'; std::exit(1); }
}
SparseState mustOk(const AdmissionOutcome& o, const char* m) { check(o.ok, m); return o.state; }
std::uint32_t addOk(SparseState& s, ChannelKind k) {
    AdmissionOutcome o = addChannel(s, k); s = mustOk(o, "addChannel"); return s.channels().back().id;
}
SparseState connectOk(SparseState& s, std::uint32_t f, std::uint32_t t, double g = 0.0) {
    return mustOk(connect(s, f, t, g), "connect");
}
SparseState mustBind(BlockPublisher& p, const SparseState& s, std::uint64_t version, std::size_t frames,
                     const char* m) {
    BindResult r = p.bind(s, version, frames);
    check(r.ok && r.shapeValid && r.error == GateError::none && p.bound() && p.authorized() &&
          p.frames() == frames, m);
    return s;
}
void checkFrame(Frame got, Frame want, const char* m) {
    check(got.l == want.l && got.r == want.r, m);
}
void checkBlock(const std::vector<Frame>& got, Frame want, const char* m) {
    for (const Frame& f : got) checkFrame(f, want, m);
}
// Independent sink spy: records a copy of every accepted block, counts
// every invocation, and can decline (return false) without recording.
struct SpySink final : BlockSink {
    bool accept = true;
    int calls = 0;
    std::vector<std::vector<std::vector<Frame>>> history; // [accepted call][output][frame]
    bool publish(std::span<const ChannelBlock> outputs) noexcept override {
        ++calls;
        if (!accept) return false;
        std::vector<std::vector<Frame>> copy;
        for (const ChannelBlock& b : outputs)
            copy.emplace_back(b.frames.begin(), b.frames.end());
        history.push_back(std::move(copy));
        return true;
    }
};
struct Inputs {
    std::vector<std::unique_ptr<std::vector<Frame>>> store;
    std::vector<ConstChannelBlock> blocks;
};
// Build `frames` copies of each input's constant frame.
Inputs makeInputs(const std::vector<std::uint32_t>& ids, const std::vector<Frame>& constants,
                  std::size_t frames) {
    Inputs in;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        in.store.push_back(std::make_unique<std::vector<Frame>>(frames, constants[i]));
        in.blocks.push_back(ConstChannelBlock{ids[i], *in.store.back()});
    }
    return in;
}
void checkScratchSentinel(BlockPublisher& p, std::size_t outputs, std::size_t frames, const char* m) {
    for (std::size_t j = 0; j < outputs; ++j) {
        std::span<const Frame> scratch = p.scratchOutput(j);
        check(scratch.size() == frames, m);
        for (const Frame& f : scratch) checkFrame(f, kPoisonSentinel, m);
    }
}
void checkAcceptedBlock(SpySink& sink, std::size_t acceptedCall, const std::vector<Frame>& want,
                        const char* m) {
    check(sink.history.size() > acceptedCall, m);
    check(sink.history[acceptedCall].size() == want.size(), m);
    for (std::size_t j = 0; j < want.size(); ++j) checkBlock(sink.history[acceptedCall][j], want[j], m);
}
// Two independent tracks at unity gain: out[j] must reproduce in[j]
// exactly, so a leaked or replayed block is visible by value.
struct TwoTrack {
    SparseState state; std::vector<std::uint32_t> in, out;
    TwoTrack() : state(mustOk(createRouter(16), "router")) {
        for (int i = 0; i < 2; ++i) in.push_back(addOk(state, ChannelKind::Input));
        for (int j = 0; j < 2; ++j) out.push_back(addOk(state, ChannelKind::Output));
        state = connectOk(state, in[0], out[0], 0.0);
        state = connectOk(state, in[1], out[1], 0.0);
        state = mustOk(start(state), "start");
    }
};
const Frame kTrack0{0.25f, -0.5f};
const Frame kTrack1{0.75f, 0.125f};

void unboundRenderPublishesNothing() {
    BlockPublisher p; SpySink sink;
    TwoTrack t;
    Inputs inputs = makeInputs(t.in, {kTrack0, kTrack1}, 4);
    PublishResult r = p.render(p.currentTicket(), inputs.blocks, sink);
    check(r.status == PublishStatus::unbound && r.frames == 0 && !r.published() && sink.calls == 0 &&
          sink.history.empty() && p.scratchOutput(0).empty(), "unbound render publishes nothing");
}

void legalTwoTrackPublishesCurrentBlockOnly() {
    BlockPublisher p; SpySink sink; TwoTrack t;
    mustBind(p, t.state, 1, 4, "bind two-track");
    const BlockPublisher::Ticket ticket = p.currentTicket();
    check(ticket.valid() && p.inputIds().size() == t.in.size() && p.outputIds().size() == t.out.size() &&
          std::equal(p.inputIds().begin(), p.inputIds().end(), t.in.begin()) &&
          std::equal(p.outputIds().begin(), p.outputIds().end(), t.out.begin()),
          "bound roster matches state");
    Inputs first = makeInputs(t.in, {kTrack0, kTrack1}, 4);
    PublishResult r = p.render(ticket, first.blocks, sink);
    check(r.published() && r.frames == 4 && sink.calls == 1, "legal block published once");
    checkAcceptedBlock(sink, 0, {kTrack0, kTrack1}, "first block reproduces distinct tracks");
    // A second legal block with different values must be the only new
    // history entry; the first accepted copy is untouched.
    Inputs second = makeInputs(t.in, {Frame{0.5f, 0.5f}, Frame{-0.25f, -0.25f}}, 4);
    check(p.render(ticket, second.blocks, sink).published(), "second legal block published");
    check(sink.calls == 2, "second block published once more");
    checkAcceptedBlock(sink, 0, {kTrack0, kTrack1}, "first block history unchanged");
    checkAcceptedBlock(sink, 1, {Frame{0.5f, 0.5f}, Frame{-0.25f, -0.25f}}, "second block is current, not replayed");
}

void shapeMismatchPublishesNothingAndPoisons() {
    BlockPublisher p; SpySink sink; TwoTrack t;
    mustBind(p, t.state, 1, 4, "bind");
    const BlockPublisher::Ticket ticket = p.currentTicket();
    Inputs good = makeInputs(t.in, {kTrack0, kTrack1}, 4);
    check(p.render(ticket, good.blocks, sink).published(), "seed legal block");
    const int callsBefore = sink.calls;

    Inputs shortBlock = makeInputs(t.in, {kTrack0, kTrack1}, 2);
    check(p.render(ticket, shortBlock.blocks, sink).status == PublishStatus::shape_mismatch &&
          sink.calls == callsBefore, "wrong frame count publishes nothing");
    checkScratchSentinel(p, 2, 4, "scratch poisoned after frame-count rejection");

    Inputs missing = makeInputs({t.in[0]}, {kTrack0}, 4);
    check(p.render(ticket, missing.blocks, sink).status == PublishStatus::shape_mismatch &&
          sink.calls == callsBefore, "missing input publishes nothing");
    checkScratchSentinel(p, 2, 4, "scratch poisoned after missing-input rejection");

    Inputs unknown = makeInputs({t.in[0], 9999u}, {kTrack0, kTrack1}, 4);
    check(p.render(ticket, unknown.blocks, sink).status == PublishStatus::shape_mismatch &&
          sink.calls == callsBefore, "unknown id publishes nothing");
    checkScratchSentinel(p, 2, 4, "scratch poisoned after unknown-id rejection");

    Inputs duplicate = makeInputs({t.in[0], t.in[0]}, {kTrack0, kTrack1}, 4);
    check(p.render(ticket, duplicate.blocks, sink).status == PublishStatus::shape_mismatch &&
          sink.calls == callsBefore, "duplicate id publishes nothing");
    checkScratchSentinel(p, 2, 4, "scratch poisoned after duplicate-id rejection");

    // Rejection -> next legal block: current values only, no sentinel,
    // no residue of the pre-rejection block.
    Inputs next = makeInputs(t.in, {Frame{-0.75f, 0.25f}, Frame{0.375f, -0.375f}}, 4);
    PublishResult r = p.render(ticket, next.blocks, sink);
    check(r.published() && sink.calls == callsBefore + 1, "legal block after rejections published");
    checkAcceptedBlock(sink, 1, {Frame{-0.75f, 0.25f}, Frame{0.375f, -0.375f}}, "post-rejection block is current only");
}

void gateRejectedInputPublishesNothingAndPoisons() {
    BlockPublisher p; SpySink sink; TwoTrack t;
    mustBind(p, t.state, 1, 4, "bind");
    const BlockPublisher::Ticket ticket = p.currentTicket();
    Inputs good = makeInputs(t.in, {kTrack0, kTrack1}, 4);
    check(p.render(ticket, good.blocks, sink).published(), "seed legal block");
    const int callsBefore = sink.calls;

    for (const float bad : {std::numeric_limits<float>::quiet_NaN(),
                            std::numeric_limits<float>::infinity()}) {
        Inputs illegal = makeInputs(t.in, {Frame{bad, 0.f}, kTrack1}, 4);
        check(p.render(ticket, illegal.blocks, sink).status == PublishStatus::gate_rejected &&
              sink.calls == callsBefore, "non-finite input rejected by gate, sink untouched");
        checkScratchSentinel(p, 2, 4, "scratch poisoned after gate rejection, not old audio");
    }
    Inputs next = makeInputs(t.in, {Frame{0.125f, 0.125f}, Frame{-0.5f, 0.75f}}, 4);
    check(p.render(ticket, next.blocks, sink).published(), "legal block after gate rejections published");
    checkAcceptedBlock(sink, 1, {Frame{0.125f, 0.125f}, Frame{-0.5f, 0.75f}}, "post-gate-rejection block is current only");
}

void staleAndInvalidBindsUnbind() {
    BlockPublisher p; SpySink sink; TwoTrack t;
    mustBind(p, t.state, 1, 4, "bind v1");
    const BlockPublisher::Ticket oldTicket = p.currentTicket();
    Inputs good = makeInputs(t.in, {kTrack0, kTrack1}, 4);
    check(p.render(oldTicket, good.blocks, sink).published(), "v1 block published");
    const int callsBefore = sink.calls;

    // Duplicate version: gate revokes, publisher unbinds. The old
    // ticket can no longer reach the sink through render().
    BindResult dup = p.bind(t.state, 1, 4);
    check(!dup.ok && dup.shapeValid && dup.error == GateError::stale_control && !p.bound() &&
          !p.authorized(), "duplicate bind fails closed and unbinds");
    check(!oldTicket.valid() || p.currentTicket() == BlockPublisher::Ticket{} || p.currentTicket() != oldTicket,
          "old binding ticket is no longer current after stale bind");
    check(p.render(oldTicket, good.blocks, sink).status == PublishStatus::unbound && sink.calls == callsBefore,
          "render after stale bind publishes nothing (old ticket dead)");
    check(p.scratchOutput(0).empty(), "unbound publisher exposes no scratch");

    // High-version invalid plan (budget mismatched to its tier):
    // consumes version 2, unbinds, then recovery under version 3.
    SparseState bad(TierBudget{32, 16, 16, 128, 8, 4});
    std::uint32_t badIn = addOk(bad, ChannelKind::Input);
    std::uint32_t badOut = addOk(bad, ChannelKind::Output);
    bad = connectOk(bad, badIn, badOut, 0.0);
    bad = mustOk(start(bad), "bad start");
    BindResult invalid = p.bind(bad, 2, 4);
    check(!invalid.ok && invalid.error == GateError::invalid_plan && !p.bound(), "invalid-plan bind unbinds");
    check(p.render(oldTicket, good.blocks, sink).status == PublishStatus::unbound && sink.calls == callsBefore,
          "render after invalid bind publishes nothing");
    mustBind(p, t.state, 3, 4, "recovery bind v3");
    const BlockPublisher::Ticket recovered = p.currentTicket();
    check(recovered.valid() && recovered != oldTicket, "recovery bind issues a fresh ticket");
    check(p.render(oldTicket, good.blocks, sink).status == PublishStatus::stale_ticket &&
          sink.calls == callsBefore, "old ticket rejected after recovery bind");
    check(p.render(recovered, good.blocks, sink).published(), "recovery bind publishes again");
    checkAcceptedBlock(sink, 1, {kTrack0, kTrack1}, "recovered block is current");
}

void unknownSourceUnbindsWithoutConsuming() {
    BlockPublisher p; SpySink sink; TwoTrack t;
    mustBind(p, t.state, 1, 4, "bind v1");
    const BlockPublisher::Ticket oldTicket = p.currentTicket();
    Inputs good = makeInputs(t.in, {kTrack0, kTrack1}, 4);
    check(p.render(oldTicket, good.blocks, sink).published(), "v1 block published");
    // Unknown source: the gate refuses without touching its ticket,
    // but the publisher still unbinds -- its binding was vouched by a
    // proposal it cannot trust -- and version 99 is not consumed.
    BindResult unknown = p.bind(t.state, 99, 4, static_cast<ControlSource>(99));
    check(!unknown.ok && unknown.shapeValid && unknown.error == GateError::unknown_source &&
          !p.bound() && p.highestControlVersion() == 1, "unknown-source bind unbinds, version not consumed");
    check(p.render(oldTicket, good.blocks, sink).status == PublishStatus::unbound,
          "render unbound after unknown source");
    mustBind(p, t.state, 2, 4, "next trusted version 2 still works");
    const BlockPublisher::Ticket next = p.currentTicket();
    check(next.valid() && next != oldTicket, "next bind issues a fresh ticket");
    check(p.render(oldTicket, good.blocks, sink).status == PublishStatus::stale_ticket &&
          sink.calls == 1, "old ticket rejected after unknown-source rebind");
    check(p.render(next, good.blocks, sink).published(), "block published after unknown-source attempt");
}

void stopAndMuteNewTicketsPublishSilenceOrPartial() {
    BlockPublisher p; SpySink sink; TwoTrack t;
    mustBind(p, t.state, 1, 4, "bind running");
    BlockPublisher::Ticket ticket = p.currentTicket();
    Inputs live = makeInputs(t.in, {kTrack0, kTrack1}, 4);
    check(p.render(ticket, live.blocks, sink).published(), "live block published");

    // Stop under a new version: published silence, NOT a rejection.
    SparseState stopped = mustOk(stop(t.state), "stop");
    mustBind(p, stopped, 2, 4, "bind stop v2");
    const BlockPublisher::Ticket stoppedTicket = p.currentTicket();
    check(p.render(ticket, live.blocks, sink).status == PublishStatus::stale_ticket &&
          sink.calls == 1, "pre-stop ticket rejected, publishes nothing");
    PublishResult rs = p.render(stoppedTicket, live.blocks, sink);
    check(rs.published() && rs.frames == 4 && sink.calls == 2, "stopped ticket publishes silence");
    checkAcceptedBlock(sink, 1, {Frame{0.f, 0.f}, Frame{0.f, 0.f}}, "stop synthesises zeros on both tracks");
    ticket = stoppedTicket;

    // Mute track 0 under a new version: legal partial -- track 0
    // silent, track 1 still carries its distinct samples.
    SparseState muted = mustOk(setMuted(t.state, t.in[0], true), "mute track 0");
    mustBind(p, muted, 3, 4, "bind mute v3");
    const BlockPublisher::Ticket mutedTicket = p.currentTicket();
    check(p.render(ticket, live.blocks, sink).status == PublishStatus::stale_ticket &&
          sink.calls == 2, "pre-mute ticket rejected, publishes nothing");
    check(p.render(mutedTicket, live.blocks, sink).published(), "muted ticket publishes partial block");
    checkAcceptedBlock(sink, 2, {Frame{0.f, 0.f}, kTrack1}, "mute silences only its track, other track legal");
    ticket = mutedTicket;

    // Restore under a new version: both tracks live again.
    mustBind(p, t.state, 4, 4, "bind restore v4");
    const BlockPublisher::Ticket restoredTicket = p.currentTicket();
    check(restoredTicket.valid() && restoredTicket != ticket, "restore issues a fresh ticket");
    check(p.render(ticket, live.blocks, sink).status == PublishStatus::stale_ticket &&
          sink.calls == 3, "pre-restore ticket rejected, publishes nothing");
    check(p.render(restoredTicket, live.blocks, sink).published(), "restored block published");
    checkAcceptedBlock(sink, 3, {kTrack0, kTrack1}, "restore reproduces both tracks");
}

void sinkRejectionIsNotPublished() {
    BlockPublisher p; SpySink sink; TwoTrack t;
    mustBind(p, t.state, 1, 4, "bind");
    const BlockPublisher::Ticket ticket = p.currentTicket();
    sink.accept = false;
    Inputs first = makeInputs(t.in, {kTrack0, kTrack1}, 4);
    PublishResult r = p.render(ticket, first.blocks, sink);
    check(r.status == PublishStatus::sink_rejected && r.frames == 4 && sink.calls == 1 &&
          sink.history.empty(), "sink decline is distinct from gate rejection and not recorded");
    sink.accept = true;
    Inputs second = makeInputs(t.in, {Frame{0.5f, -0.25f}, Frame{-0.125f, 0.625f}}, 4);
    check(p.render(ticket, second.blocks, sink).published(), "block after sink decline published");
    check(sink.history.size() == 1, "declined block never entered history");
    checkAcceptedBlock(sink, 0, {Frame{0.5f, -0.25f}, Frame{-0.125f, 0.625f}}, "only the accepted block is recorded");
}

void shapeChangeAndInvalidShape() {
    BlockPublisher p; SpySink sink; TwoTrack t;
    mustBind(p, t.state, 1, 4, "bind frames 4");
    const BlockPublisher::Ticket firstTicket = p.currentTicket();
    check(p.render(firstTicket, makeInputs(t.in, {kTrack0, kTrack1}, 4).blocks, sink).published(),
          "frames-4 block");
    // Same roster, new frame count: rebind reallocates scratch and
    // the new shape governs immediately.
    mustBind(p, t.state, 2, 2, "rebind frames 2");
    const BlockPublisher::Ticket secondTicket = p.currentTicket();
    Inputs two = makeInputs(t.in, {kTrack0, kTrack1}, 2);
    check(p.render(firstTicket, two.blocks, sink).status == PublishStatus::stale_ticket,
          "old-shape ticket rejected after shape change");
    check(p.render(secondTicket, two.blocks, sink).published() && sink.history.back().size() == 2 &&
          sink.history.back()[0].size() == 2, "frames-2 block after shape change");
    check(p.frames() == 2, "bound frame count follows rebind");
    // Zero / oversized frame counts are shape failures, not gate
    // submissions: they unbind without consuming a control version.
    BindResult zero = p.bind(t.state, 3, 0);
    check(!zero.ok && !zero.shapeValid && !p.bound(), "zero frames unbinds");
    check(p.render(secondTicket, two.blocks, sink).status == PublishStatus::unbound,
          "render unbound after zero-frame bind");
    BindResult huge = p.bind(t.state, 3, fw::sparse_exec::kMaxBlockFrames + 1);
    check(!huge.ok && !huge.shapeValid && p.highestControlVersion() == 2,
          "oversized frames unbinds without consuming version 3");
    mustBind(p, t.state, 3, 4, "version 3 still available after shape failures");
}
void zeroVersionIsStaleOnFreshPublisher() {
    BlockPublisher p; SpySink sink; TwoTrack t;
    Inputs good = makeInputs(t.in, {kTrack0, kTrack1}, 4);
    BindResult zero = p.bind(t.state, 0, 4);
    check(!zero.ok && zero.shapeValid && zero.error == GateError::stale_control &&
          !p.bound() && !p.authorized() && p.highestControlVersion() == 0 && !p.savedState(),
          "zero control version rejected on fresh publisher without binding");
    check(p.render(p.currentTicket(), good.blocks, sink).status == PublishStatus::unbound &&
          sink.calls == 0, "render after fresh zero-version bind publishes nothing");
    mustBind(p, t.state, 1, 4, "version 1 is first accepted publisher epoch");
    const BlockPublisher::Ticket ticket = p.currentTicket();
    check(ticket.valid(), "first accepted publisher epoch issues a ticket");
    check(p.render(ticket, good.blocks, sink).published() && sink.calls == 1,
          "v1 publisher publishes after zero-version rejection");
}
void foreignOwnerTicketsAndExplicitUnbindFailClosed() {
    TwoTrack t;
    Inputs inputs = makeInputs(t.in, {kTrack0, kTrack1}, 4);
    BlockPublisher a;
    BlockPublisher b;
    SpySink sinkA;
    SpySink sinkB;
    mustBind(a, t.state, 1, 4, "owner a bind v1");
    mustBind(b, t.state, 1, 4, "owner b bind v1");
    const BlockPublisher::Ticket first = a.currentTicket();
    const BlockPublisher::Ticket foreign = b.currentTicket();
    check(first.valid() && foreign.valid() && first != foreign && first.version == 1 &&
          foreign.version == 1 && first.owner != foreign.owner,
          "same version on two owners issues distinct owner-bound tickets");

    // Different owner, same control version: rejected before the gate.
    check(a.render(foreign, inputs.blocks, sinkA).status == PublishStatus::stale_ticket &&
          sinkA.calls == 0 && sinkA.history.empty(), "foreign ticket rejected on owner a");
    checkScratchSentinel(a, 2, 4, "foreign ticket rejection poisons owner a scratch");
    check(b.render(first, inputs.blocks, sinkB).status == PublishStatus::stale_ticket &&
          sinkB.calls == 0 && sinkB.history.empty(), "foreign ticket rejected on owner b");
    checkScratchSentinel(b, 2, 4, "foreign ticket rejection poisons owner b scratch");
    check(b.render(foreign, inputs.blocks, sinkB).published() && sinkB.calls == 1,
          "owner b's own ticket still publishes");
    checkAcceptedBlock(sinkB, 0, {kTrack0, kTrack1}, "owner b publishes its current block");

    // Same owner, rebind under a newer version: the old ticket is stale
    // and the new ticket alone publishes.
    mustBind(a, t.state, 2, 4, "owner a rebind v2");
    const BlockPublisher::Ticket second = a.currentTicket();
    check(second.valid() && second != first && second.owner == first.owner &&
          second.version == 2, "same-owner rebind issues a fresh version ticket");
    check(a.render(first, inputs.blocks, sinkA).status == PublishStatus::stale_ticket &&
          sinkA.calls == 0, "old ticket rejected after same-owner rebind");
    checkScratchSentinel(a, 2, 4, "stale ticket rejection poisons scratch");
    check(a.render(second, inputs.blocks, sinkA).published() && sinkA.calls == 1,
          "current ticket publishes after same-owner rebind");
    checkAcceptedBlock(sinkA, 0, {kTrack0, kTrack1}, "rebound owner a publishes current block");

    // Explicit unbind invalidates the current ticket without consuming a
    // version; a fresh bind under the next version revives only its own.
    a.unbind();
    check(!a.bound() && !a.authorized() && !a.currentTicket().valid(),
          "explicit unbind clears binding and current ticket");
    check(a.render(second, inputs.blocks, sinkA).status == PublishStatus::unbound &&
          sinkA.calls == 1, "render after explicit unbind publishes nothing");
    mustBind(a, t.state, 3, 4, "owner a rebind v3 after unbind");
    const BlockPublisher::Ticket third = a.currentTicket();
    check(third.valid() && third != second && third.owner == second.owner &&
          third.version == 3, "rebind after unbind issues a fresh ticket");
    check(a.render(second, inputs.blocks, sinkA).status == PublishStatus::stale_ticket &&
          sinkA.calls == 1, "pre-unbind ticket stays stale after recovery");
    check(a.render(third, inputs.blocks, sinkA).published() && sinkA.calls == 2,
          "recovered ticket publishes");
}

void eightByEightTicketPathPreservesSavedStateAndHighWater() {
    SparseState state = mustOk(createRouter(16), "8x8 router");
    std::vector<std::uint32_t> in;
    std::vector<std::uint32_t> out;
    for (int i = 0; i < 8; ++i) in.push_back(addOk(state, ChannelKind::Input));
    for (int j = 0; j < 8; ++j) out.push_back(addOk(state, ChannelKind::Output));
    for (const std::uint32_t to : out)
        for (const std::uint32_t from : in) state = connectOk(state, from, to, 0.0);
    state = mustOk(start(state), "8x8 start");
    check(state.edgeCount() == 64, "8x8 plan carries all 64 edges");

    BlockPublisher p;
    SpySink sink;
    BindResult bind = p.bind(state, 1, 8);
    check(bind.ok && p.bound() && p.authorized() && p.highestControlVersion() == 1 &&
          p.savedState() && *p.savedState() == state,
          "8x8 bind saves the full plan verbatim at version 1");
    const BlockPublisher::Ticket ticket = p.currentTicket();
    check(ticket.valid() && ticket.version == 1, "8x8 bind issues a valid ticket");

    std::vector<Frame> constants;
    for (int i = 0; i < 8; ++i)
        constants.push_back(Frame{static_cast<float>(i + 1), -static_cast<float>(i + 1)});
    Inputs inputs = makeInputs(in, constants, 8);
    PublishResult rendered = p.render(ticket, inputs.blocks, sink);
    check(rendered.published() && rendered.frames == 8 && sink.calls == 1,
          "8x8 ticket render publishes once");
    check(sink.history.size() == 1 && sink.history[0].size() == 8,
          "8x8 publish carries eight outputs");
    for (const auto& channel : sink.history[0])
        checkBlock(channel, Frame{36.0f, -36.0f}, "8x8 unity fan-in sums all eight inputs");

    // A stale duplicate proposal fails closed, drops the binding, and
    // leaves the saved plan and high-water mark intact for recovery.
    BindResult stale = p.bind(state, 1, 8);
    check(!stale.ok && stale.error == GateError::stale_control && !p.bound() &&
          p.highestControlVersion() == 1 && p.savedState() && *p.savedState() == state,
          "8x8 stale proposal preserves saved state and high-water mark");
    check(p.render(ticket, inputs.blocks, sink).status == PublishStatus::unbound &&
          sink.calls == 1, "old 8x8 ticket publishes nothing after stale proposal");
}

} // namespace
int main() {
    unboundRenderPublishesNothing();
    legalTwoTrackPublishesCurrentBlockOnly();
    shapeMismatchPublishesNothingAndPoisons();
    gateRejectedInputPublishesNothingAndPoisons();
    staleAndInvalidBindsUnbind();
    unknownSourceUnbindsWithoutConsuming();
    stopAndMuteNewTicketsPublishSilenceOrPartial();
    sinkRejectionIsNotPublished();
    shapeChangeAndInvalidShape();
    zeroVersionIsStaleOnFreshPublisher();
    foreignOwnerTicketsAndExplicitUnbindFailClosed();
    eightByEightTicketPathPreservesSavedStateAndHighWater();
    std::cout << "sparse_block_publisher_tests: all checks passed\n";
    return 0;
}
