// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::sparse_shadow_session::MatrixShadowSession.
// Device-free, offline, synthetic signals only. Not a production check.
// Built by the portable native CTest target; can also be compiled
// directly with:
//   g++ -std=c++20 -Wall -Wextra -Wpedantic -I apps/native
//       tests/desktop/sparse_matrix_shadow_session_tests.cpp apps/native/audio/effects.cpp -o shadow_session_tests
#include "audio/sparse_matrix_shadow_session.hpp"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <utility>
#include <vector>

// Synthetic one-shot allocation failure injection, following the
// multitrack tests' pattern: no production hook is added. The test
// replaces global operator new and throws std::bad_alloc once for an
// allocation size in the armed inclusive range. A range or lower
// bound lets a large allocation match even when an STL implementation
// adds alignment or growth overhead, while still excluding every
// smaller allocation; each test asserts that the fault actually fired
// on the intended allocation. The guard disarms on scope exit, before
// any check or teardown allocation.
namespace {
struct AllocationFailure {
    std::size_t minBytes = 0;
    std::size_t maxBytes = 0;
    int remaining = 0;
    bool hit = false;
    std::size_t hitBytes = 0;
};
AllocationFailure g_allocationFailure;
} // namespace

void* operator new(std::size_t size) {
    if (g_allocationFailure.remaining > 0 &&
        size >= g_allocationFailure.minBytes && size <= g_allocationFailure.maxBytes) {
        --g_allocationFailure.remaining;
        g_allocationFailure.hit = true;
        g_allocationFailure.hitBytes = size;
        throw std::bad_alloc();
    }
    if (void* const block = std::malloc(size == 0 ? 1 : size)) return block;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* block) noexcept { std::free(block); }
void operator delete(void* block, std::size_t) noexcept { std::free(block); }
void operator delete[](void* block) noexcept { std::free(block); }
void operator delete[](void* block, std::size_t) noexcept { std::free(block); }

namespace {
class ThrowOnAllocation {
public:
    explicit ThrowOnAllocation(std::size_t bytes) : ThrowOnAllocation(bytes, bytes) {}
    ThrowOnAllocation(std::size_t minBytes, std::size_t maxBytes) {
        g_allocationFailure = AllocationFailure{minBytes, maxBytes, 1, false, 0};
    }
    ~ThrowOnAllocation() { g_allocationFailure = AllocationFailure{}; }
    bool fired() const noexcept { return g_allocationFailure.hit; }
    std::size_t firedBytes() const noexcept { return g_allocationFailure.hitBytes; }
    ThrowOnAllocation(const ThrowOnAllocation&) = delete;
    ThrowOnAllocation& operator=(const ThrowOnAllocation&) = delete;
};

using namespace fw;
using namespace fw::sparse_exec;
using namespace fw::sparse_gate;
using namespace fw::sparse_publish;
using namespace fw::sparse_shadow;
using namespace fw::sparse_shadow_session;

void check(bool ok, const char* message) {
    if (!ok) { std::cerr << "Failed: " << message << '\n'; std::exit(1); }
}
bool approx(double a, double b, double tol = 1e-6) { return std::fabs(a - b) <= tol; }

Matrix baseMatrix(unsigned inputs, unsigned outputs) {
    Matrix m;
    m.inputs = inputs;
    m.outputs = outputs;
    return m;
}
void setSend(Matrix& m, unsigned i, unsigned j, float gain) { m.sends[i][j] = {gain, gain}; }

ExternalRosterIdentity identityFor(std::uint32_t in0, std::uint32_t in1,
                                   std::uint32_t out0, std::uint32_t out1) {
    ExternalRosterIdentity id;
    id.inputIds = {in0, in1, 0, 0, 0, 0, 0, 0};
    id.outputIds = {out0, out1, 0, 0, 0, 0, 0, 0};
    return id;
}
ShadowRequest requestFor(const Matrix& m, const ExternalRosterIdentity& identity,
                         bool stopped = false) {
    ShadowRequest request;
    request.matrix = &m;
    request.stopped = stopped;
    request.externalIdentity = identity;
    return request;
}
ShadowRequest unmappedRequest(const Matrix& m, bool stopped = false) {
    ShadowRequest request;
    request.matrix = &m;
    request.stopped = stopped;
    return request;
}

struct SpySink final : BlockSink {
    int calls = 0;
    std::vector<std::vector<std::vector<Frame>>> history;
    bool publish(std::span<const ChannelBlock> outputs) noexcept override {
        ++calls;
        std::vector<std::vector<Frame>> copy;
        for (const ChannelBlock& b : outputs) copy.emplace_back(b.frames.begin(), b.frames.end());
        history.push_back(std::move(copy));
        return true;
    }
};
struct Inputs {
    std::vector<std::unique_ptr<std::vector<Frame>>> store;
    std::vector<ConstChannelBlock> blocks;
};
Inputs makeInputs(const std::vector<std::uint32_t>& ids, const std::vector<Frame>& constants,
                  std::size_t frames) {
    Inputs in;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        in.store.push_back(std::make_unique<std::vector<Frame>>(frames, constants[i]));
        in.blocks.push_back(ConstChannelBlock{ids[i], *in.store.back()});
    }
    return in;
}
void checkFrame(Frame got, Frame want, const char* message) {
    check(approx(got.l, want.l) && approx(got.r, want.r), message);
}
// Dense reference for the 2x2 fixture: sends (0,0)=1, (0,1)=0.5, (1,1)=2.
void checkDenseBlock(const SpySink& sink, std::size_t call, Frame in0, Frame in1, const char* message) {
    check(sink.history.size() > call, message);
    check(sink.history[call].size() == 2, message);
    checkFrame(sink.history[call][0][0], in0, message);
    checkFrame(sink.history[call][1][0],
               {0.5f * in0.l + 2.0f * in1.l, 0.5f * in0.r + 2.0f * in1.r}, message);
}
void checkNoSnapshot(const MatrixShadowSession& session, const char* message) {
    check(!session.bound() && !session.authorized() && session.currentSnapshot() == nullptr &&
          !session.localInputIdFor(1001) && !session.localOutputIdFor(2001) &&
          !session.externalInputIdFor(1) && !session.externalOutputIdFor(3), message);
}
void checkUnboundRender(MatrixShadowSession& session, SpySink& sink, const char* message) {
    const int callsBefore = sink.calls;
    Inputs inputs = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(session.currentTicket(), inputs.blocks, sink).status == PublishStatus::unbound &&
          sink.calls == callsBefore, message);
}
Matrix denseFixture() {
    Matrix m = baseMatrix(2, 2);
    setSend(m, 0, 0, 1.0f);
    setSend(m, 0, 1, 0.5f);
    setSend(m, 1, 1, 2.0f);
    return m;
}

void unboundRenderPublishesNothing() {
    MatrixShadowSession session;
    SpySink sink;
    check(session.highestControlVersion() == 0, "fresh session has no high-water mark");
    checkNoSnapshot(session, "fresh session has no snapshot");
    checkUnboundRender(session, sink, "unbound render publishes nothing");
}

void bindsAndPublishesDenseReference() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    SessionBindResult r = session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4);
    check(r.ok && r.error == SessionError::none && r.controlVersion == 1 &&
          r.highestControlVersion == 1 && session.bound() && session.authorized() &&
          session.frames() == 4 && session.highestControlVersion() == 1, "explicit-roster bind v1");
    check(session.currentSnapshot() != nullptr && session.currentSnapshot()->hasExternalIdentity,
          "current snapshot carries the explicit roster");
    check(session.localInputIdFor(1001) == std::optional<std::uint32_t>{1} &&
          session.localInputIdFor(1002) == std::optional<std::uint32_t>{2} &&
          session.localOutputIdFor(2001) == std::optional<std::uint32_t>{3} &&
          session.externalOutputIdFor(4) == std::optional<std::uint32_t>{2002},
          "lookups resolve against the bound snapshot");
    check(session.inputIds().size() == 2 && session.inputIds()[0] == 1 &&
          session.outputIds().size() == 2 && session.outputIds()[1] == 4, "publisher roster is local ids");
    const MatrixShadowSession::Ticket ticket = session.currentTicket();
    check(ticket.valid(), "successful bind issues an owner-bound ticket");
    const Frame in0{0.25f, -0.5f}, in1{0.75f, 0.125f};
    Inputs inputs = makeInputs({*session.localInputIdFor(1001), *session.localInputIdFor(1002)},
                               {in0, in1}, 4);
    check(session.render(ticket, inputs.blocks, sink).published() && sink.calls == 1,
          "bound render publishes once");
    checkDenseBlock(sink, 0, in0, in1, "published block matches dense reference");
}

void reshuffleRebindsUnderNewLocalIds() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind before reshuffle");
    const MatrixShadowSession::Ticket oldTicket = session.currentTicket();
    // Local id 1/2 name external 1001/1002 in the old mapping.
    Inputs oldInputs = makeInputs({*session.localInputIdFor(1001), *session.localInputIdFor(1002)},
                                  {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(oldTicket, oldInputs.blocks, sink).published() && sink.calls == 1,
          "old binding publishes before reshuffle");
    // Reorder: external ids 1001/1002 swap slots. Local ids follow slots,
    // so 1001 moves from local 1 to local 2 while the local id set {1,2}
    // stays identical. A stale caller presenting the old local-id-keyed
    // inputs is rejected by its old binding ticket, not accepted as fresh.
    SessionBindResult r = session.bind(requestFor(m, identityFor(1002, 1001, 2001, 2002)), 2, 4);
    check(r.ok && session.highestControlVersion() == 2, "reshuffled bind v2");
    check(session.localInputIdFor(1001) == std::optional<std::uint32_t>{2} &&
          session.localInputIdFor(1002) == std::optional<std::uint32_t>{1},
          "reshuffle remaps external ids to new local ids");
    const MatrixShadowSession::Ticket newTicket = session.currentTicket();
    check(newTicket.valid() && newTicket != oldTicket, "reshuffle issues a fresh binding ticket");
    check(oldInputs.blocks[0].id == *session.localInputIdFor(1002) &&
          oldInputs.blocks[1].id == *session.localInputIdFor(1001),
          "old local ids still match the new roster set by value");
    check(session.render(oldTicket, oldInputs.blocks, sink).status == PublishStatus::stale_ticket &&
          sink.calls == 1, "stale ticket rejects old local-id inputs after external roster swap");
    const Frame slot0{0.25f, -0.5f}, slot1{0.75f, 0.125f}; // By slot, not by external id.
    Inputs inputs = makeInputs({*session.localInputIdFor(1002), *session.localInputIdFor(1001)},
                               {slot0, slot1}, 4);
    check(session.render(newTicket, inputs.blocks, sink).published(), "fresh ticket render publishes");
    checkDenseBlock(sink, 1, slot0, slot1, "reshuffled block follows slots via new mapping");
}

void missingExternalIdentityFailsClosed() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind v1 with roster");
    MatrixShadowSession::Ticket ticket = session.currentTicket();
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(ticket, good.blocks, sink).published(), "v1 publishes before missing-roster attempt");
    // The unmapped request would convert fine on its own; the session
    // must refuse it and fail closed instead of falling back to local ids.
    SessionBindResult r = session.bind(unmappedRequest(m), 2, 4);
    check(!r.ok && r.error == SessionError::missing_external_identity &&
          r.shadowError == ShadowError::none && session.highestControlVersion() == 2,
          "missing explicit roster rejected and consumes v2");
    checkNoSnapshot(session, "missing roster drops binding and snapshot");
    checkUnboundRender(session, sink, "render after missing roster publishes nothing");
    // Same version cannot be retried even with a roster now supplied.
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 2, 4).error ==
              SessionError::stale_control,
          "consumed v2 is stale for the corrected request");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 3, 4).ok, "recovery bind v3");
    ticket = session.currentTicket();
    check(session.render(ticket, good.blocks, sink).published(), "recovered bind publishes again");
}

void conversionFailureFailsClosedAndConsumesVersion() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind v1");
    MatrixShadowSession::Ticket ticket = session.currentTicket();
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(ticket, good.blocks, sink).published(), "v1 publishes");

    Matrix bad = m;
    bad.sends[0][0] = {1.0f, 0.5f}; // Asymmetric: convertShadow rejects it.
    SessionBindResult r = session.bind(requestFor(bad, identityFor(1001, 1002, 2001, 2002)), 2, 4);
    check(!r.ok && r.error == SessionError::conversion &&
          r.shadowError == ShadowError::asymmetric && session.highestControlVersion() == 2,
          "conversion failure reported with shadow error and consumes v2");
    checkNoSnapshot(session, "conversion failure drops binding and snapshot");
    checkUnboundRender(session, sink, "render after conversion failure publishes nothing");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 2, 4).error ==
              SessionError::stale_control,
          "failed conversion cannot be retried at v2");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 3, 4).ok, "recovery bind v3");
    ticket = session.currentTicket();
    check(session.render(ticket, good.blocks, sink).published(), "recovered bind publishes again");

    // A duplicate external id is a conversion failure too.
    ExternalRosterIdentity dup = identityFor(1001, 1001, 2001, 2002);
    SessionBindResult dupResult = session.bind(requestFor(m, dup), 4, 4);
    check(!dupResult.ok && dupResult.error == SessionError::conversion &&
          dupResult.shadowError == ShadowError::externalIdentity, "duplicate roster id rejected by conversion");
    checkNoSnapshot(session, "duplicate roster drops binding and snapshot");
    checkUnboundRender(session, sink, "render after duplicate roster publishes nothing");
}

void staleAndDuplicateCommandsFailClosed() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind v1");
    // Duplicate version with an asymmetric Matrix: stale must win over
    // conversion, proving the high-water check runs before any work
    // and the old command cannot smuggle a new plan in.
    Matrix bad = m;
    bad.sends[0][0] = {1.0f, 0.5f};
    SessionBindResult dup = session.bind(requestFor(bad, identityFor(3001, 1002, 2001, 2002)), 1, 4);
    check(!dup.ok && dup.error == SessionError::stale_control &&
          dup.shadowError == ShadowError::none && session.highestControlVersion() == 1,
          "duplicate version fails closed without converting");
    checkNoSnapshot(session, "stale command drops binding and snapshot");
    checkUnboundRender(session, sink, "render after stale command publishes nothing");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 0, 4).error ==
              SessionError::stale_control,
          "lower version is stale too");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 2, 4).ok, "new version re-authorises");
    const MatrixShadowSession::Ticket ticket = session.currentTicket();
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(ticket, good.blocks, sink).published(), "re-authorised bind publishes again");
}

void unknownSourceChangesNothing() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind v1");
    MatrixShadowSession::Ticket ticket = session.currentTicket();
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(ticket, good.blocks, sink).published(), "v1 publishes");
    SessionBindResult r = session.bind(requestFor(m, identityFor(3001, 1002, 2001, 2002)), 99, 4,
                                       static_cast<ControlSource>(99));
    check(!r.ok && r.error == SessionError::unknown_source &&
          session.highestControlVersion() == 1 && session.bound(), "unknown source neither consumes nor unbinds");
    check(session.localInputIdFor(1001) == std::optional<std::uint32_t>{1}, "snapshot untouched by unknown source");
    check(session.currentTicket() == ticket, "unknown source keeps the current binding ticket");
    check(session.render(ticket, good.blocks, sink).published(), "binding still publishes after unknown source");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 2, 4).ok, "next trusted version works");
}

void publisherShapeFailureFailsClosed() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind v1 frames 4");
    SessionBindResult r = session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 2, 0);
    check(!r.ok && r.error == SessionError::publisher && r.gateError == GateError::none &&
          session.highestControlVersion() == 2, "zero-frame bind fails as publisher error and consumes v2");
    checkNoSnapshot(session, "shape failure drops binding and snapshot");
    checkUnboundRender(session, sink, "render after shape failure publishes nothing");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 2, 4).error ==
              SessionError::stale_control,
          "shape failure cannot be retried at v2");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 3, 4).ok, "recovery bind v3 frames 4");
    const MatrixShadowSession::Ticket ticket = session.currentTicket();
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(ticket, good.blocks, sink).published(), "recovered bind publishes again");
}

void stoppedRebindPublishesSilence() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind running v1");
    const MatrixShadowSession::Ticket running = session.currentTicket();
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(running, good.blocks, sink).published(), "running bind publishes");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002), true), 2, 4).ok, "bind stopped v2");
    const MatrixShadowSession::Ticket stopped = session.currentTicket();
    check(stopped.valid() && stopped != running, "stopped bind issues a new ticket");
    check(session.render(running, good.blocks, sink).status == PublishStatus::stale_ticket &&
          sink.calls == 1, "pre-stop ticket rejected, publishes nothing");
    check(session.render(stopped, good.blocks, sink).published() && sink.history.back().size() == 2 &&
          sink.history.back()[0][0].l == 0.0f && sink.history.back()[1][0].r == 0.0f,
          "stopped rebind publishes silence, not a rejection");
}

void explicitUnbindDropsSnapshotWithoutConsuming() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind v1");
    const MatrixShadowSession::Ticket oldTicket = session.currentTicket();
    session.unbind();
    check(session.highestControlVersion() == 1, "explicit unbind does not move the high-water mark");
    check(!session.currentTicket().valid(), "explicit unbind invalidates the current ticket");
    checkNoSnapshot(session, "explicit unbind drops binding and snapshot");
    Inputs inputs = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(oldTicket, inputs.blocks, sink).status == PublishStatus::unbound &&
          sink.calls == 0, "render after explicit unbind publishes nothing");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 2, 4).ok, "bind v2 after unbind");
    const MatrixShadowSession::Ticket newTicket = session.currentTicket();
    check(newTicket.valid() && newTicket != oldTicket, "rebind after unbind issues a fresh ticket");
    check(session.render(oldTicket, inputs.blocks, sink).status == PublishStatus::stale_ticket &&
          sink.calls == 0, "old ticket still rejected after fresh bind");
}

void conversionAllocationFailureFailsClosed() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "alloc: bind v1");
    MatrixShadowSession::Ticket ticket = session.currentTicket();
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(ticket, good.blocks, sink).published(), "alloc: v1 publishes before conversion fault");

    // convertShadow's first allocation is requests.reserve(inputs *
    // outputs): 4 SendRequests. Faulting exactly that size must not
    // let bad_alloc escape bind(), must consume v2, and must drop the
    // old snapshot and publisher binding.
    SessionBindResult r;
    bool threw = false;
    bool faultHit = false;
    std::size_t faultBytes = 0;
    try {
        ThrowOnAllocation fault(4 * sizeof(SendRequest));
        r = session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 2, 4);
        faultHit = fault.fired();
        faultBytes = fault.firedBytes();
    } catch (...) {
        threw = true;
    }
    check(!threw, "alloc: conversion bad_alloc is contained, not propagated");
    check(faultHit && faultBytes == 4 * sizeof(SendRequest),
          "alloc: conversion fault actually hit the reserve allocation");
    check(!r.ok && r.error == SessionError::allocation &&
          r.shadowError == ShadowError::none && r.gateError == GateError::none &&
          session.highestControlVersion() == 2,
          "alloc: conversion allocation failure is a structured error and consumes v2");
    checkNoSnapshot(session, "alloc: conversion allocation failure drops binding and snapshot");
    checkUnboundRender(session, sink, "alloc: render after conversion allocation failure publishes nothing");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 2, 4).error ==
              SessionError::stale_control,
          "alloc: consumed v2 is stale for the corrected request");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 3, 4).ok, "alloc: recovery bind v3");
    ticket = session.currentTicket();
    check(session.render(ticket, good.blocks, sink).published(), "alloc: recovered bind publishes again");
}

void publisherAllocationFailureFailsClosed() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "alloc: bind v1 frames 4");
    MatrixShadowSession::Ticket ticket = session.currentTicket();
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(ticket, good.blocks, sink).published(), "alloc: v1 publishes before publisher fault");

    // A 8192-frame rebind grows the publisher scratch to
    // 2 outputs * 8192 frames * sizeof(Frame) bytes (128 KiB). That is
    // far above every earlier allocation convertShadow and the gate
    // make for the 2x2 denseFixture plan (measured locally: max 480
    // bytes), so matching any allocation at or above the requested
    // scratch bytes faults only BlockPublisher::bind()'s adoptShape,
    // after the gate has already accepted the new plan, even if the
    // STL allocator requests alignment or growth overhead beyond the
    // exact byte count. The old session let bad_alloc escape there
    // with the previous binding still reported bound; the fixed one
    // must fail closed instead. Assert the fault fired so a missed
    // injection cannot pass as an unarmed successful bind.
    constexpr std::size_t scratchBytes = 2u * 8192u * sizeof(Frame);
    SessionBindResult r;
    bool threw = false;
    bool faultHit = false;
    std::size_t faultBytes = 0;
    try {
        ThrowOnAllocation fault(scratchBytes, std::numeric_limits<std::size_t>::max());
        r = session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 2, 8192);
        faultHit = fault.fired();
        faultBytes = fault.firedBytes();
    } catch (...) {
        threw = true;
    }
    check(!threw, "alloc: publisher bad_alloc is contained, not propagated");
    check(faultHit && faultBytes >= scratchBytes,
          "alloc: publisher fault actually hit the large publisher scratch allocation");
    check(!r.ok && r.error == SessionError::allocation &&
          r.shadowError == ShadowError::none && r.gateError == GateError::none &&
          session.highestControlVersion() == 2,
          "alloc: publisher allocation failure is a structured error and consumes v2");
    checkNoSnapshot(session, "alloc: publisher allocation failure drops binding and snapshot");
    checkUnboundRender(session, sink, "alloc: render after publisher allocation failure publishes nothing");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 2, 4).error ==
              SessionError::stale_control,
          "alloc: consumed v2 is stale for the corrected request");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 3, 4).ok, "alloc: recovery bind v3");
    ticket = session.currentTicket();
    check(session.render(ticket, good.blocks, sink).published(), "alloc: recovered bind publishes again");
}
void zeroVersionIsNeverAnEpoch() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    // Zero is the default/unset control version. Even a request that
    // would otherwise fail missing-roster must be rejected as stale,
    // before conversion, and must not authorize or bind anything.
    SessionBindResult zero = session.bind(unmappedRequest(m), 0, 4);
    check(!zero.ok && zero.error == SessionError::stale_control &&
          zero.controlVersion == 0 && zero.highestControlVersion == 0 &&
          !session.bound() && !session.authorized() &&
          session.highestControlVersion() == 0 && session.currentSnapshot() == nullptr,
          "zero control version rejected on fresh session without converting");
    checkNoSnapshot(session, "zero-version fresh rejection leaves no snapshot");
    checkUnboundRender(session, sink, "render after fresh zero-version rejection publishes nothing");

    // Version 1 is still the first valid epoch after the rejected zero.
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok,
          "version 1 is first accepted session epoch");
    MatrixShadowSession::Ticket ticket = session.currentTicket();
    Inputs good = makeInputs({*session.localInputIdFor(1001), *session.localInputIdFor(1002)},
                             {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(ticket, good.blocks, sink).published() && sink.calls == 1,
          "v1 session publishes after zero-version rejection");

    // On a bound session zero is stale like any other lower version:
    // the old snapshot/ticket are dropped, high-water stays at 1, and
    // the previous roster is not re-authorised by zero.
    SessionBindResult staleZero = session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 0, 4);
    check(!staleZero.ok && staleZero.error == SessionError::stale_control &&
          staleZero.controlVersion == 0 && staleZero.highestControlVersion == 1 &&
          session.highestControlVersion() == 1,
          "zero control version is stale on a bound session and does not move high-water");
    checkNoSnapshot(session, "zero-version stale proposal drops binding and snapshot");
    checkUnboundRender(session, sink, "render after stale zero-version proposal publishes nothing");

    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 2, 4).ok,
          "recovery bind v2 after stale zero-version proposal");
    ticket = session.currentTicket();
    Inputs recovered = makeInputs({*session.localInputIdFor(1001), *session.localInputIdFor(1002)},
                                  {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(ticket, recovered.blocks, sink).published() && sink.calls == 2,
          "recovered v2 session publishes again");
}
void foreignOwnerTicketsAndMuteTransitionDoNotPublishUnexpectedly() {
    Matrix m = denseFixture();
    MatrixShadowSession a;
    MatrixShadowSession b;
    SpySink sinkA;
    SpySink sinkB;
    ShadowRequest request = requestFor(m, identityFor(1001, 1002, 2001, 2002));
    check(a.bind(request, 1, 4).ok && b.bind(request, 1, 4).ok,
          "two sessions bind the same version independently");
    const MatrixShadowSession::Ticket ticketA = a.currentTicket();
    const MatrixShadowSession::Ticket ticketB = b.currentTicket();
    check(ticketA.valid() && ticketB.valid() && ticketA != ticketB &&
          ticketA.version == 1 && ticketB.version == 1 && ticketA.owner != ticketB.owner,
          "same version on different owners issues distinct owner-bound tickets");

    Inputs inputs = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(a.render(ticketB, inputs.blocks, sinkA).status == PublishStatus::stale_ticket &&
          sinkA.calls == 0 && sinkA.history.empty(), "foreign owner ticket rejected on session a");
    check(b.render(ticketA, inputs.blocks, sinkB).status == PublishStatus::stale_ticket &&
          sinkB.calls == 0 && sinkB.history.empty(), "foreign owner ticket rejected on session b");
    check(a.render(ticketA, inputs.blocks, sinkA).published() && sinkA.calls == 1,
          "session a publishes with its own ticket");
    checkDenseBlock(sinkA, 0, {0.25f, -0.5f}, {0.75f, 0.125f}, "session a output matches dense reference");
    check(b.render(ticketB, inputs.blocks, sinkB).published() && sinkB.calls == 1,
          "session b publishes with its own ticket");

    // Mute under a new version on owner a: the old ticket publishes
    // nothing, the new ticket publishes the legal partial block, and
    // owner b's binding/ticket stay untouched.
    ShadowRequest muted = request;
    muted.inputMuted[0] = true;
    SessionBindResult rm = a.bind(muted, 2, 4);
    check(rm.ok, "muted rebind v2 on owner a");
    const MatrixShadowSession::Ticket mutedTicket = a.currentTicket();
    check(mutedTicket.valid() && mutedTicket != ticketA && mutedTicket.owner == ticketA.owner &&
          mutedTicket.version == 2, "mute rebind issues a fresh version ticket");
    check(a.render(ticketA, inputs.blocks, sinkA).status == PublishStatus::stale_ticket &&
          sinkA.calls == 1, "pre-mute ticket rejected, publishes nothing");
    check(a.render(mutedTicket, inputs.blocks, sinkA).published() && sinkA.calls == 2 &&
          sinkA.history.back().size() == 2, "muted ticket publishes one partial block");
    checkFrame(sinkA.history.back()[0][0], {0.0f, 0.0f}, "muted input 0 contributes nothing to output 0");
    checkFrame(sinkA.history.back()[1][0], {1.5f, 0.25f}, "output 1 keeps 2 * input 1 after muting input 0");
    check(b.currentTicket() == ticketB && b.render(ticketB, inputs.blocks, sinkB).published() &&
          sinkB.calls == 2, "owner b binding and ticket unaffected by owner a mute");
}

void failedBindRejectsOldTicketAndPreservesHighWater() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok,
          "failed-bind case binds v1");
    const MatrixShadowSession::Ticket oldTicket = session.currentTicket();
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(oldTicket, good.blocks, sink).published() && sink.calls == 1,
          "v1 publishes before failure cases");

    // Unknown source changes nothing and publishes nothing.
    SessionBindResult unknown = session.bind(requestFor(m, identityFor(3001, 1002, 2001, 2002)),
                                             99, 4, static_cast<ControlSource>(99));
    check(!unknown.ok && unknown.error == SessionError::unknown_source &&
          session.currentTicket() == oldTicket && session.highestControlVersion() == 1 &&
          sink.calls == 1, "unknown source keeps ticket, high-water and sink untouched");
    check(session.render(oldTicket, good.blocks, sink).published() && sink.calls == 2,
          "current ticket still publishes after unknown source");

    // Failed conversion consumes v2, fails closed, and leaves the old
    // ticket unable to publish anything.
    Matrix bad = m;
    bad.sends[0][0] = {1.0f, 0.5f};
    SessionBindResult failed = session.bind(requestFor(bad, identityFor(1001, 1002, 2001, 2002)), 2, 4);
    check(!failed.ok && failed.error == SessionError::conversion &&
          failed.shadowError == ShadowError::asymmetric && session.highestControlVersion() == 2 &&
          !session.bound() && !session.authorized() && !session.currentTicket().valid(),
          "failed conversion consumes v2 and drops binding");
    check(session.render(oldTicket, good.blocks, sink).status == PublishStatus::unbound &&
          sink.calls == 2, "old ticket publishes nothing after failed bind");

    // Fresh recovery version v3 issues a new ticket; the old ticket
    // stays stale and the fresh one publishes.
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 3, 4).ok,
          "recovery bind v3 after failed bind");
    const MatrixShadowSession::Ticket fresh = session.currentTicket();
    check(fresh.valid() && fresh != oldTicket && fresh.owner == oldTicket.owner &&
          fresh.version == 3 && session.highestControlVersion() == 3,
          "recovery issues a fresh version-3 ticket");
    check(session.render(oldTicket, good.blocks, sink).status == PublishStatus::stale_ticket &&
          sink.calls == 2, "old ticket stays stale after recovery");
    check(session.render(fresh, good.blocks, sink).published() && sink.calls == 3,
          "fresh recovery ticket publishes");
}

} // namespace

int main() {
    unboundRenderPublishesNothing();
    bindsAndPublishesDenseReference();
    reshuffleRebindsUnderNewLocalIds();
    missingExternalIdentityFailsClosed();
    conversionFailureFailsClosedAndConsumesVersion();
    staleAndDuplicateCommandsFailClosed();
    unknownSourceChangesNothing();
    publisherShapeFailureFailsClosed();
    stoppedRebindPublishesSilence();
    explicitUnbindDropsSnapshotWithoutConsuming();
    conversionAllocationFailureFailsClosed();
    publisherAllocationFailureFailsClosed();
    zeroVersionIsNeverAnEpoch();
    foreignOwnerTicketsAndMuteTransitionDoNotPublishUnexpectedly();
    failedBindRejectsOldTicketAndPreservesHighWater();
    std::cout << "sparse_matrix_shadow_session_tests: all checks passed\n";
    return 0;
}
