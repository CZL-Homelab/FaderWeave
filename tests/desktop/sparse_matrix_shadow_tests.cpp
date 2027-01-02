// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::sparse_shadow::convertShadow.
// Device-free, offline, synthetic signals only. Not a production check.
// Built by the portable native CTest target (linking fw_mix for the FX
// draft/plan calls in the rejection fixture); can also be compiled
// directly with:
//   g++ -std=c++20 -Wall -Wextra -Wpedantic -I apps/native
//       tests/desktop/sparse_matrix_shadow_tests.cpp apps/native/audio/effects.cpp -o shadow_tests
#include "audio/sparse_matrix_shadow.hpp"
#include "audio/sparse_block_publisher.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace {
using namespace fw;
using namespace fw::sparse_shadow;
using namespace fw::sparse_publish;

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

ShadowResult convert(const Matrix& m, bool stopped = false,
                     std::array<bool, maxInputs> inMuted = {}, std::array<bool, maxOutputs> outMuted = {}) {
    ShadowRequest request;
    request.matrix = &m;
    request.stopped = stopped;
    request.inputMuted = inMuted;
    request.outputMuted = outMuted;
    return convertShadow(request);
}
ShadowResult mustConvert(const Matrix& m, bool stopped = false) {
    ShadowResult r = convert(m, stopped);
    check(r.ok && r.error == ShadowError::none, "conversion succeeds");
    return r;
}
void expectError(const Matrix& m, ShadowError want, const char* message) {
    ShadowResult r = convert(m);
    check(!r.ok && r.error == want && r.state.channels().empty(), message);
}

void acceptsSymmetric8x8() {
    Matrix m = baseMatrix(8, 8);
    const float gains[] = {0.5f, 1.0f, 2.0f, 0.25f, 3.5f, 0.0011f, 0.0f, 1.5f};
    std::size_t nonzero = 0;
    for (unsigned i = 0; i < 8; ++i)
        for (unsigned j = 0; j < 8; ++j) {
            setSend(m, i, j, gains[(i * 8 + j) % 8]);
            if (gains[(i * 8 + j) % 8] != 0.0f) ++nonzero;
        }
    const auto sendsBefore = m.sends;
    ShadowResult r = mustConvert(m);
    check(r.inputs == 8 && r.outputs == 8 && r.edges == nonzero, "8x8 shape and edge count");
    check(r.state.tier() == 16 && !r.state.stopped() && r.state.edgeCount() == nonzero, "tier 16 running state");
    for (unsigned i = 0; i < 8; ++i) check(r.inputIds[i] == i + 1, "input ids are slots 1..8");
    for (unsigned j = 0; j < 8; ++j) check(r.outputIds[j] == 9 + j, "output ids are slots 9..16");
    bool unchanged = true;
    for (unsigned i = 0; i < 8; ++i)
        for (unsigned j = 0; j < 8; ++j)
            unchanged = unchanged && m.sends[i][j].l == sendsBefore[i][j].l &&
                        m.sends[i][j].r == sendsBefore[i][j].r;
    check(unchanged, "input Matrix is not mutated");
    bool foundTwo = false;
    for (const Edge& e : r.state.edges())
        if (e.from == r.inputIds[0] && e.to == r.outputIds[0]) {
            foundTwo = approx(e.gain, 20.0 * std::log10(0.5), 1e-9); // gains[0] for (0,0)
        }
    check(foundTwo, "unity-cell edge stores the dB gain");
}

void stopAndMuteAreExplicit() {
    Matrix m = baseMatrix(2, 2);
    setSend(m, 0, 0, 1.0f);
    setSend(m, 0, 1, 0.5f);
    setSend(m, 1, 1, 2.0f);
    check(mustConvert(m, true).state.stopped(), "stopped request stays stopped");
    std::array<bool, maxInputs> inMuted{};
    inMuted[0] = true;
    std::array<bool, maxOutputs> outMuted{};
    outMuted[1] = true;
    ShadowResult r = convert(m, false, inMuted, outMuted);
    check(r.ok && !r.state.stopped(), "running request starts");
    check(r.state.channels()[0].muted && r.state.channels()[3].muted &&
          !r.state.channels()[1].muted && !r.state.channels()[2].muted, "mutes land on the right channels");
    bool sawMuted = false, sawBusMuted = false, sawOpen = false;
    for (const GateLevel& level : levels(r.state)) {
        if (level.from == r.inputIds[0] && level.to == r.outputIds[0]) sawMuted = level.reason == GateReason::Muted;
        if (level.from == r.inputIds[1] && level.to == r.outputIds[1]) sawBusMuted = level.reason == GateReason::BusMuted;
        if (level.from == r.inputIds[0] && level.to == r.outputIds[1]) sawBusMuted = sawBusMuted; // muted source wins
        if (level.reason == GateReason::Open) sawOpen = true;
    }
    check(sawMuted && sawBusMuted && !sawOpen, "sparse gates close muted sends without dropping edges");
    check(r.state.edgeCount() == 3, "mutes do not remove configured edges");
}

void rejectsInexpressiblePlans() {
    Matrix good = baseMatrix(2, 2);
    setSend(good, 0, 0, 1.0f);
    expectError(baseMatrix(0, 2), ShadowError::shape, "zero inputs rejected");
    ShadowRequest nullReq;
    check(!convertShadow(nullReq).ok && convertShadow(nullReq).error == ShadowError::shape, "null Matrix rejected");

    Matrix asym = good; asym.sends[0][0] = {1.0f, 0.5f};
    expectError(asym, ShadowError::asymmetric, "asymmetric send rejected");
    Matrix nan = good; nan.sends[1][1] = {std::numeric_limits<float>::quiet_NaN(), 0.0f};
    expectError(nan, ShadowError::nonFinite, "NaN send rejected");
    Matrix inf = good; inf.sends[0][1].l = inf.sends[0][1].r = std::numeric_limits<float>::infinity();
    expectError(inf, ShadowError::nonFinite, "infinite send rejected");

    for (float bad : {-1.0f, 4.0f, 0.0005f}) { // negative, >12 dB, <-60 dB
        Matrix g = good; setSend(g, 0, 0, bad);
        expectError(g, ShadowError::gainRange, "out-of-range gain rejected");
    }
    Matrix proc = good; proc.processing[0].highPass = true;
    expectError(proc, ShadowError::processing, "input processing rejected");
    Matrix mode = good; mode.modes[0] = BusMode::mono;
    expectError(mode, ShadowError::busMode, "mono bus rejected");
    Matrix align = good; align.alignment[1].frames = 48;
    expectError(align, ShadowError::alignment, "alignment rejected");
    Matrix dsp = good;
    fx::Draft draft;
    check(draft.append(L"mono", 0, 0, {}), "draft mono node");
    check(dsp.effects.attach(0, 0, draft), "attach send rack");
    expectError(dsp, ShadowError::dsp, "send DSP rejected");
    Matrix busDsp = good;
    fx::Draft busDraft;
    check(busDraft.append(L"mono", 0, 0, {}), "draft bus node");
    check(busDsp.effects.attach(fx::bus, 0, busDraft), "attach bus rack");
    expectError(busDsp, ShadowError::dsp, "bus DSP rejected");
}


ShadowResult convertExternal(const Matrix& m, ExternalRosterIdentity identity, bool stopped = false) {
    ShadowRequest request;
    request.matrix = &m;
    request.stopped = stopped;
    request.externalIdentity = std::move(identity);
    return convertShadow(request);
}
void expectExternalError(const Matrix& m, ExternalRosterIdentity identity, const char* message) {
    ShadowResult r = convertExternal(m, identity);
    check(!r.ok && r.error == ShadowError::externalIdentity && !r.hasExternalIdentity &&
          r.state.channels().empty() && r.inputExternalIds[0] == 0 && r.outputExternalIds[0] == 0, message);
    check(!localInputIdFor(r, 0xA1) && !localOutputIdFor(r, 0xA1) &&
          !externalInputIdFor(r, 1) && !externalOutputIdFor(r, 3), "rejected mapping yields no lookups");
}

void externalIdentityRoundTrips() {
    Matrix m = baseMatrix(2, 2);
    setSend(m, 0, 0, 1.0f);
    setSend(m, 1, 1, 0.5f);
    // 0xA1 names both an input and an output: namespaces are independent.
    ExternalRosterIdentity identity;
    identity.inputIds = {0xA1, 0xA2, 0, 0, 0, 0, 0, 0};
    identity.outputIds = {0xA1, 0xB2, 0, 0, 0, 0, 0, 0};
    ShadowResult r = convertExternal(m, identity);
    check(r.ok && r.hasExternalIdentity, "external identity accepted");
    check(r.inputExternalIds == identity.inputIds && r.outputExternalIds == identity.outputIds,
          "result echoes the supplied external mapping verbatim");
    check(localInputIdFor(r, 0xA1) == std::optional<std::uint32_t>{1} &&
          localInputIdFor(r, 0xA2) == std::optional<std::uint32_t>{2}, "external -> local input ids");
    check(localOutputIdFor(r, 0xA1) == std::optional<std::uint32_t>{3} &&
          localOutputIdFor(r, 0xB2) == std::optional<std::uint32_t>{4}, "external -> local output ids");
    check(externalInputIdFor(r, 1) == std::optional<std::uint32_t>{0xA1} &&
          externalOutputIdFor(r, 4) == std::optional<std::uint32_t>{0xB2}, "local -> external ids");
    check(!localInputIdFor(r, 0x99) && !localInputIdFor(r, 0) && !externalInputIdFor(r, 3) &&
          !externalOutputIdFor(r, 1) && !localOutputIdFor(r, 0xA2),
          "unknown, zero and cross-direction lookups miss");
    // No mapping supplied: local ids only, nothing inherited or invented.
    ShadowResult plain = mustConvert(m);
    check(!plain.hasExternalIdentity && plain.inputExternalIds[0] == 0 &&
          !localInputIdFor(plain, 0xA1), "unmapped conversion carries no external identity");
}

void externalIdentityRejectsMissingDuplicateAndStray() {
    Matrix m = baseMatrix(2, 2);
    setSend(m, 0, 0, 1.0f);
    ExternalRosterIdentity good;
    good.inputIds = {0xA1, 0xA2, 0, 0, 0, 0, 0, 0};
    good.outputIds = {0xA1, 0xB2, 0, 0, 0, 0, 0, 0};
    ExternalRosterIdentity missing = good; missing.inputIds[1] = 0;
    expectExternalError(m, missing, "missing active input external id rejected");
    ExternalRosterIdentity missingOut = good; missingOut.outputIds[0] = 0;
    expectExternalError(m, missingOut, "missing active output external id rejected");
    ExternalRosterIdentity dupIn = good; dupIn.inputIds[1] = 0xA1;
    expectExternalError(m, dupIn, "duplicate input external id rejected");
    ExternalRosterIdentity dupOut = good; dupOut.outputIds[1] = 0xA1;
    expectExternalError(m, dupOut, "duplicate output external id rejected");
    ExternalRosterIdentity stray = good; stray.inputIds[2] = 0xC3; // Inactive slot.
    expectExternalError(m, stray, "non-zero inactive slot rejected");
    expectExternalError(m, ExternalRosterIdentity{}, "all-zero mapping rejected as missing");
}

void externalIdentityDoesNotCarryOverRosterChanges() {
    Matrix m = baseMatrix(2, 2);
    setSend(m, 0, 0, 1.0f);
    setSend(m, 0, 1, 0.5f);
    setSend(m, 1, 1, 2.0f);
    auto identityFor = [](std::uint32_t in0, std::uint32_t in1, std::uint32_t out0, std::uint32_t out1) {
        ExternalRosterIdentity id;
        id.inputIds = {in0, in1, 0, 0, 0, 0, 0, 0};
        id.outputIds = {out0, out1, 0, 0, 0, 0, 0, 0};
        return id;
    };
    // Same-label replacement: identical slot/gain profile, but slot 0 is a
    // different channel, so the caller supplies a fresh external id. The
    // local id is still 1 in both snapshots -- it is not persistent.
    ShadowResult first = convertExternal(m, identityFor(1001, 1002, 2001, 2002));
    ShadowResult replaced = convertExternal(m, identityFor(3001, 1002, 2001, 2002));
    check(first.ok && replaced.ok && first.inputIds[0] == 1 && replaced.inputIds[0] == 1,
          "replacement reuses the same local id");
    check(localInputIdFor(first, 1001) == std::optional<std::uint32_t>{1} &&
          !localInputIdFor(replaced, 1001) &&
          localInputIdFor(replaced, 3001) == std::optional<std::uint32_t>{1},
          "replacement needs a fresh mapping; old result resolves only itself");

    // Reorder: the same two external input ids swap slots. Local ids
    // follow slots, not channels, so 1001 moves from local 1 to local 2.
    ShadowResult reordered = convertExternal(m, identityFor(1002, 1001, 2001, 2002));
    check(reordered.ok && localInputIdFor(reordered, 1001) == std::optional<std::uint32_t>{2} &&
          localInputIdFor(first, 1001) == std::optional<std::uint32_t>{1},
          "reorder remaps external ids to new local ids in a fresh snapshot");

    // Shape change: adding an input shifts every output local id, while
    // the external output ids stay put. The old 2-input mapping cannot
    // cover the new shape and must be replaced, not carried over.
    Matrix grown = baseMatrix(3, 2);
    setSend(grown, 0, 0, 1.0f);
    setSend(grown, 1, 1, 2.0f);
    expectExternalError(grown, identityFor(1001, 1002, 2001, 2002), "grown shape rejects stale mapping");
    ExternalRosterIdentity grownId = identityFor(1001, 1002, 2001, 2002);
    grownId.inputIds[2] = 1003;
    ShadowResult g = convertExternal(grown, grownId);
    check(g.ok && g.inputIds[2] == 3 && localOutputIdFor(g, 2001) == std::optional<std::uint32_t>{4} &&
          localOutputIdFor(first, 2001) == std::optional<std::uint32_t>{3} &&
          localInputIdFor(g, 1003) == std::optional<std::uint32_t>{3},
          "shape change shifts output local ids under unchanged external ids");
    // And a later unmapped conversion inherits nothing from the mapped ones.
    check(!mustConvert(grown).hasExternalIdentity, "no carry-over into unmapped conversion");
}

struct SpySink final : BlockSink {
    int calls = 0;
    std::vector<std::vector<std::vector<Frame>>> history;
    bool publish(std::span<const fw::sparse_exec::ChannelBlock> outputs) noexcept override {
        ++calls;
        std::vector<std::vector<Frame>> copy;
        for (const auto& b : outputs) copy.emplace_back(b.frames.begin(), b.frames.end());
        history.push_back(std::move(copy));
        return true;
    }
};
void checkApproxFrame(Frame got, Frame want, const char* message) {
    check(approx(got.l, want.l) && approx(got.r, want.r), message);
}
void denseComparisonThroughPublisher() {
    Matrix m = baseMatrix(2, 2);
    setSend(m, 0, 0, 1.0f);
    setSend(m, 0, 1, 0.5f);
    setSend(m, 1, 1, 2.0f); // (1,0) stays zero: no edge.
    ShadowResult r = mustConvert(m);
    check(r.inputIds[0] == 1 && r.inputIds[1] == 2 && r.outputIds[0] == 3 && r.outputIds[1] == 4,
          "dense fixture ids");

    BlockPublisher publisher;
    SpySink sink;
    BindResult bind = publisher.bind(r.state, 1, 4);
    check(bind.ok && publisher.bound(), "publisher binds shadow state");
    const BlockPublisher::Ticket runningTicket = publisher.currentTicket();
    check(runningTicket.valid(), "bind issues a valid binding ticket");
    std::vector<Frame> in0(4, {0.25f, -0.5f}), in1(4, {0.75f, 0.125f});
    std::array<fw::sparse_exec::ConstChannelBlock, 2> inputs{
        fw::sparse_exec::ConstChannelBlock{r.inputIds[0], in0},
        fw::sparse_exec::ConstChannelBlock{r.inputIds[1], in1}};
    check(publisher.render(runningTicket, inputs, sink).published() && sink.calls == 1,
          "running shadow publishes");
    // Dense reference straight from Matrix.sends, input-major.
    checkApproxFrame(sink.history[0][0][0], {0.25f, -0.5f}, "dense out0 = 1 * in0");
    checkApproxFrame(sink.history[0][1][0], {1.625f, 0.0f}, "dense out1 = 0.5*in0 + 2*in1");

    // Stop is a new-version bind: silence is published, not a rejection.
    check(publisher.bind(mustConvert(m, true).state, 2, 4).ok, "stopped bind");
    const BlockPublisher::Ticket stoppedTicket = publisher.currentTicket();
    check(stoppedTicket.valid() && stoppedTicket != runningTicket, "stopped bind issues a new ticket");
    check(publisher.render(runningTicket, inputs, sink).status == PublishStatus::stale_ticket &&
          sink.calls == 1, "pre-stop ticket rejected");
    check(publisher.render(stoppedTicket, inputs, sink).published(), "stopped shadow publishes silence");
    checkApproxFrame(sink.history[1][0][0], {0.0f, 0.0f}, "stopped out0 silent");
    checkApproxFrame(sink.history[1][1][0], {0.0f, 0.0f}, "stopped out1 silent");

    std::array<bool, maxInputs> inMuted{};
    inMuted[0] = true;
    ShadowResult muted = convert(m, false, inMuted);
    check(muted.ok && publisher.bind(muted.state, 3, 4).ok, "muted bind");
    const BlockPublisher::Ticket mutedTicket = publisher.currentTicket();
    check(mutedTicket.valid() && mutedTicket != stoppedTicket, "muted bind issues a new ticket");
    check(publisher.render(stoppedTicket, inputs, sink).status == PublishStatus::stale_ticket &&
          sink.calls == 2, "pre-mute ticket rejected");
    check(publisher.render(mutedTicket, inputs, sink).published(), "muted shadow publishes");
    checkApproxFrame(sink.history[2][0][0], {0.0f, 0.0f}, "muted in0 contributes nothing");
    checkApproxFrame(sink.history[2][1][0], {1.5f, 0.25f}, "muted out1 = 2 * in1 only");
}
} // namespace

int main() {
    acceptsSymmetric8x8();
    stopAndMuteAreExplicit();
    rejectsInexpressiblePlans();
    externalIdentityRoundTrips();
    externalIdentityRejectsMissingDuplicateAndStray();
    externalIdentityDoesNotCarryOverRosterChanges();
    denseComparisonThroughPublisher();
    return 0;
}
