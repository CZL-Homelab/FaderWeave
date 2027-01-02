// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::sparse_shadow_session::MatrixShadowSession.
// Device-free, offline, synthetic signals only. Not a production check
// and deliberately not registered in CMake: compile directly with
//   g++ -std=c++20 -Wall -Wextra -Wpedantic -I apps/native
//       tests/desktop/sparse_matrix_shadow_session_tests.cpp apps/native/audio/effects.cpp -o shadow_session_tests
// and run the binary.
#include "audio/sparse_matrix_shadow_session.hpp"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace {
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
    check(session.render(inputs.blocks, sink).status == PublishStatus::unbound &&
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
    const Frame in0{0.25f, -0.5f}, in1{0.75f, 0.125f};
    Inputs inputs = makeInputs({*session.localInputIdFor(1001), *session.localInputIdFor(1002)},
                               {in0, in1}, 4);
    check(session.render(inputs.blocks, sink).published() && sink.calls == 1, "bound render publishes once");
    checkDenseBlock(sink, 0, in0, in1, "published block matches dense reference");
}

void reshuffleRebindsUnderNewLocalIds() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind before reshuffle");
    // Reorder: external ids 1001/1002 swap slots. Local ids follow slots,
    // so 1001 moves from local 1 to local 2. Only a new-version bind with
    // a fresh explicit mapping may rebind; the old mapping must not apply.
    SessionBindResult r = session.bind(requestFor(m, identityFor(1002, 1001, 2001, 2002)), 2, 4);
    check(r.ok && session.highestControlVersion() == 2, "reshuffled bind v2");
    check(session.localInputIdFor(1001) == std::optional<std::uint32_t>{2} &&
          session.localInputIdFor(1002) == std::optional<std::uint32_t>{1},
          "reshuffle remaps external ids to new local ids");
    const Frame slot0{0.25f, -0.5f}, slot1{0.75f, 0.125f}; // By slot, not by external id.
    Inputs inputs = makeInputs({*session.localInputIdFor(1002), *session.localInputIdFor(1001)},
                               {slot0, slot1}, 4);
    check(session.render(inputs.blocks, sink).published(), "reshuffled render publishes");
    checkDenseBlock(sink, 0, slot0, slot1, "reshuffled block follows slots via new mapping");
}

void missingExternalIdentityFailsClosed() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind v1 with roster");
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(good.blocks, sink).published(), "v1 publishes before missing-roster attempt");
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
    check(session.render(good.blocks, sink).published(), "recovered bind publishes again");
}

void conversionFailureFailsClosedAndConsumesVersion() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind v1");
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(good.blocks, sink).published(), "v1 publishes");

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
    check(session.render(good.blocks, sink).published(), "recovered bind publishes again");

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
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(good.blocks, sink).published(), "re-authorised bind publishes again");
}

void unknownSourceChangesNothing() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind v1");
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(good.blocks, sink).published(), "v1 publishes");
    SessionBindResult r = session.bind(requestFor(m, identityFor(3001, 1002, 2001, 2002)), 99, 4,
                                       static_cast<ControlSource>(99));
    check(!r.ok && r.error == SessionError::unknown_source &&
          session.highestControlVersion() == 1 && session.bound(), "unknown source neither consumes nor unbinds");
    check(session.localInputIdFor(1001) == std::optional<std::uint32_t>{1}, "snapshot untouched by unknown source");
    check(session.render(good.blocks, sink).published(), "binding still publishes after unknown source");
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
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(good.blocks, sink).published(), "recovered bind publishes again");
}

void stoppedRebindPublishesSilence() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind running v1");
    Inputs good = makeInputs({1, 2}, {Frame{0.25f, -0.5f}, Frame{0.75f, 0.125f}}, 4);
    check(session.render(good.blocks, sink).published(), "running bind publishes");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002), true), 2, 4).ok, "bind stopped v2");
    check(session.render(good.blocks, sink).published() && sink.history.back().size() == 2 &&
          sink.history.back()[0][0].l == 0.0f && sink.history.back()[1][0].r == 0.0f,
          "stopped rebind publishes silence, not a rejection");
}

void explicitUnbindDropsSnapshotWithoutConsuming() {
    Matrix m = denseFixture();
    MatrixShadowSession session;
    SpySink sink;
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 1, 4).ok, "bind v1");
    session.unbind();
    check(session.highestControlVersion() == 1, "explicit unbind does not move the high-water mark");
    checkNoSnapshot(session, "explicit unbind drops binding and snapshot");
    checkUnboundRender(session, sink, "render after explicit unbind publishes nothing");
    check(session.bind(requestFor(m, identityFor(1001, 1002, 2001, 2002)), 2, 4).ok, "bind v2 after unbind");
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
    std::cout << "sparse_matrix_shadow_session_tests: all checks passed\n";
    return 0;
}
