// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic parity check: production fw::Mixer
// (apps/native/audio/mixer.cpp) vs fw::sparse_shadow_session::
// MatrixShadowSession. Device-free, offline, synthetic signals only.
// Not a production check. Built by the portable native CTest target,
// linked against the real fw_mix library (never a host or device path);
// it can also be compiled directly with the real Mixer/FX sources:
//   g++ -std=c++20 -Wall -Wextra -Wpedantic -I apps/native
//       tests/desktop/sparse_matrix_native_parity_tests.cpp
//       apps/native/audio/mixer.cpp apps/native/audio/effects.cpp
//       apps/native/audio/programme.cpp apps/native/audio/audition.cpp
//       apps/native/audio/ambience.cpp apps/native/audio/short_ir.cpp
//       apps/native/audio/true_peak.cpp -o sparse_matrix_native_parity_tests
// No host, device, file, timer, thread or network is touched, the
// Mixer is never replaced or patched, and no shadow result ever
// drives a Mixer. The Mixer remains the audio authority; this file
// only compares its steady-state output with the shadow's.
//
// Parity boundary -- read before trusting a passing run.
//   * Only expressible, steady-state plans are compared: 2 inputs x
//     2 outputs, symmetric stereo sends in (0, 1], no input
//     processing, stereo buses, no FX racks and zero alignment.
//     Asymmetric sends, processing, mono/swap, FX and alignment are
//     rejected by convertShadow() by design and are out of scope.
//   * The Mixer is stateful; the shadow is stateless and pre-limiter.
//     Mixer ticks 0-1 render silence while each Timeline primes
//     (reserve = Timeline::target = 960 frames), tick 2 renders the
//     first captured block with the 240-frame opening slew, and
//     only ticks >= 3 render the capture from exactly two blocks
//     earlier at the configured gain. The shadow renders the block
//     it is handed, immediately, with no lag, slew or limiter.
//     Equality is therefore asserted only for Mixer tick >= 3
//     against the shadow's render of the same source block
//     (tick - 2), never against the shadow's current block.
//   * The steady-state signals stay below the Mixer limiter ceiling
//     (0.89125094f, -1 dBFS), so the limiter stays at unity and is
//     not part of the parity claim. The limiter's clean/clamp
//     sanitisation, processing, FX and clock-drift paths are not
//     compared here at all.
//   * Hard close uses different mechanisms with the same steady
//     result: zeroing a Mixer send vs. a shadow mute gate. A shadow
//     stopped bind publishes synthesised silence, which is not the
//     same as Mixer start-up priming; the over-ceiling case shows
//     the shadow passing peaks the Mixer limits. Both divergences
//     are asserted as divergences (startupAndOverCeilingAreNotParity),
//     never as parity. A passing run claims nothing about start-up,
//     transients, gain changes, loud material or any rejected plan.
#include "audio/mixer.hpp"
#include "audio/sparse_matrix_shadow_session.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <vector>

namespace {
using namespace fw;

constexpr float kCeiling = 0.89125094f; // Mixer limiter ceiling (-1 dBFS).
constexpr unsigned kLagBlocks = 2;      // Capture blocks ahead of a steady render.

void check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << "Failed: " << message << '\n';
        std::exit(1);
    }
}
bool near(float a, float b, float tol = 1e-6f) { return std::abs(a - b) <= tol; }

using Block = std::array<Frame, period>;

// fw::Mixer owns ~3.5 MiB of timelines/scratch, so keep it on the heap:
// stack instances overflow MSVC's default 1 MiB stack reserve. This is
// test-fixture storage only; Mixer and its audio path are unchanged.
std::unique_ptr<Mixer> makeMixer() { return std::make_unique<Mixer>(); }

// Expressible parity plan: gains (0,0)=0.5, (0,1)=0.25, (1,0)=0.5,
// (1,1)=0.5. Every gain round-trips exactly through the shadow's
// dB conversion (verified by the steady-state comparison itself).
Matrix parityMatrix() {
    Matrix m;
    m.inputs = 2;
    m.outputs = 2;
    m.sends[0][0] = {0.5f, 0.5f};
    m.sends[0][1] = {0.25f, 0.25f};
    m.sends[1][0] = {0.5f, 0.5f};
    m.sends[1][1] = {0.5f, 0.5f};
    return m;
}

sparse_shadow::ExternalRosterIdentity identityFor() {
    sparse_shadow::ExternalRosterIdentity identity;
    identity.inputIds = {1001, 1002, 0, 0, 0, 0, 0, 0};
    identity.outputIds = {2001, 2002, 0, 0, 0, 0, 0, 0};
    return identity;
}

sparse_shadow::ShadowRequest requestFor(const Matrix& m, bool stopped = false,
                                        std::array<bool, maxInputs> inMuted = {},
                                        std::array<bool, maxOutputs> outMuted = {}) {
    sparse_shadow::ShadowRequest request;
    request.matrix = &m;
    request.stopped = stopped;
    request.inputMuted = inMuted;
    request.outputMuted = outMuted;
    request.externalIdentity = identityFor();
    return request;
}

// Recording sink: copies every published block synchronously, as the
// BlockSink contract requires. `history` is indexed by render tick.
struct RecordingSink final : sparse_publish::BlockSink {
    std::vector<std::vector<std::vector<Frame>>> history;
    bool publish(std::span<const sparse_exec::ChannelBlock> outputs) noexcept override {
        std::vector<std::vector<Frame>> copy;
        for (const sparse_exec::ChannelBlock& b : outputs)
            copy.emplace_back(b.frames.begin(), b.frames.end());
        history.push_back(std::move(copy));
        return true;
    }
};

// Distinct, deterministic, below-ceiling source material: every
// frame of every input is a known function of its capture index, so
// a FIFO displacement of even one frame breaks the comparison.
Block sourceBlock(unsigned input, unsigned tick) {
    Block block{};
    const unsigned base = tick * period;
    for (unsigned k = 0; k < period; ++k) {
        const unsigned n = base + k;
        if (input == 0)
            block[k] = {0.001f * static_cast<float>(1 + (n * 3 + 11) % 199),
                        -0.001f * static_cast<float>(1 + (n * 5 + 7) % 173)};
        else
            block[k] = {0.001f * static_cast<float>(1 + (n * 11 + 29) % 211),
                        0.001f * static_cast<float>(1 + (n * 13 + 3) % 167)};
    }
    return block;
}

// Expected steady output of `output` for source block `sourceTick`,
// computed directly from the parity plan in float arithmetic.
Frame expectedFrame(unsigned output, unsigned sourceTick, unsigned k) {
    const Block in0 = sourceBlock(0, sourceTick);
    const Block in1 = sourceBlock(1, sourceTick);
    if (output == 0)
        return {0.5f * in0[k].l + 0.5f * in1[k].l, 0.5f * in0[k].r + 0.5f * in1[k].r};
    return {0.25f * in0[k].l + 0.5f * in1[k].l, 0.25f * in0[k].r + 0.5f * in1[k].r};
}

void checkBlockNear(const Block& got, const std::vector<Frame>& want, const char* message) {
    check(want.size() == period, message);
    for (unsigned k = 0; k < period; ++k)
        check(near(got[k].l, want[k].l) && near(got[k].r, want[k].r), message);
}

// One lockstep tick: the same two captured blocks feed the Mixer
// (capture then render) and the shadow (immediate render). The
// caller owns `in0`/`in1` for the duration of the shadow render.
void tickBoth(Mixer& mixer, sparse_shadow_session::MatrixShadowSession& session,
              const sparse_shadow_session::MatrixShadowSession::Ticket& ticket,
              RecordingSink& sink, const Block& in0, const Block& in1,
              Block& out0, Block& out1) {
    mixer.capture(0, in0);
    mixer.capture(1, in1);
    mixer.render(0, out0);
    mixer.render(1, out1);
    const std::vector<Frame> a(in0.begin(), in0.end());
    const std::vector<Frame> b(in1.begin(), in1.end());
    const std::array<sparse_exec::ConstChannelBlock, 2> blocks{{
        sparse_exec::ConstChannelBlock{session.inputIds()[0],
                                       std::span<const Frame>(a)},
        sparse_exec::ConstChannelBlock{session.inputIds()[1],
                                       std::span<const Frame>(b)},
    }};
    check(session.render(ticket, blocks, sink).published(), "shadow publishes every parity tick");
}

// Steady-state parity: warm-up and slew are asserted as Mixer-only
// behaviour; from tick 3 on, the Mixer renders source block tick-2
// and must match both the direct reference and the shadow's render
// of that same source block, frame for frame, on both outputs.
void steadyStateParity() {
    Matrix m = parityMatrix();
    auto mixer = makeMixer();
    mixer->apply(m);
    sparse_shadow_session::MatrixShadowSession session;
    RecordingSink sink;
    check(session.bind(requestFor(m), 1, period).ok, "shadow binds parity plan at version 1");
    const auto ticket = session.currentTicket();
    check(ticket.valid(), "parity bind issues a binding ticket");

    Block out0{}, out1{};
    float maxDiff = 0;
    for (unsigned tick = 0; tick < 8; ++tick) {
        const Block in0 = sourceBlock(0, tick);
        const Block in1 = sourceBlock(1, tick);
        tickBoth(*mixer, session, ticket, sink, in0, in1, out0, out1);
        check(sink.history.size() == tick + 1, "one shadow publish per tick");
        if (tick < kLagBlocks) {
            // Priming: the Mixer is still silent while the shadow
            // already renders this block at full gain. Different
            // mechanisms; assert the divergence, not parity.
            for (const Frame f : out0) check(f.l == 0 && f.r == 0, "warm-up tick 0-1: Mixer silent");
            for (const Frame f : out1) check(f.l == 0 && f.r == 0, "warm-up tick 0-1: Mixer silent");
            check(near(sink.history[tick][0][0].l, expectedFrame(0, tick, 0).l),
                  "warm-up tick 0-1: shadow renders immediately");
            continue;
        }
        if (tick == kLagBlocks) {
            // First primed block: the opening slew ramps the gain
            // over 240 frames. Frame 0 is barely open, frame 239 is
            // fully open; the shadow shows no such ramp.
            const Frame first = expectedFrame(0, 0, 0);
            check(out0[0].l > 0 && out0[0].l < first.l * 0.01f, "first primed block opens with slew");
            check(near(out0[239].l, expectedFrame(0, 0, 239).l) &&
                      near(out0[239].r, expectedFrame(0, 0, 239).r),
                  "slew reaches full gain by frame 239");
            check(near(sink.history[tick][0][0].l, expectedFrame(0, tick, 0).l),
                  "shadow has no opening slew");
            continue;
        }
        // Steady state: Mixer tick renders source block tick-2.
        const unsigned source = tick - kLagBlocks;
        std::vector<Frame> want0(period), want1(period);
        for (unsigned k = 0; k < period; ++k) {
            want0[k] = expectedFrame(0, source, k);
            want1[k] = expectedFrame(1, source, k);
            maxDiff = std::max(maxDiff, std::abs(out0[k].l - want0[k].l));
            maxDiff = std::max(maxDiff, std::abs(out0[k].r - want0[k].r));
            maxDiff = std::max(maxDiff, std::abs(out1[k].l - want1[k].l));
            maxDiff = std::max(maxDiff, std::abs(out1[k].r - want1[k].r));
        }
        checkBlockNear(out0, want0, "steady Mixer output 0 matches direct reference");
        checkBlockNear(out1, want1, "steady Mixer output 1 matches direct reference");
        check(sink.history[source][0].size() == period && sink.history[source][1].size() == period,
              "shadow history holds both outputs");
        for (unsigned k = 0; k < period; ++k) {
            check(near(out0[k].l, sink.history[source][0][k].l) &&
                      near(out0[k].r, sink.history[source][0][k].r),
                  "steady Mixer output 0 matches shadow render of source block");
            check(near(out1[k].l, sink.history[source][1][k].l) &&
                      near(out1[k].r, sink.history[source][1][k].r),
                  "steady Mixer output 1 matches shadow render of source block");
        }
    }
    const Meters meters = mixer->readMeters();
    check(!meters.limited[0] && !meters.limited[1], "steady parity stayed below the limiter ceiling");
    std::cout << "steadyStateParity: max |Mixer - reference| = " << maxDiff << "\n";
}

// Independent hard close. The Mixer closes a path by zeroing its
// send; the shadow closes it with a mute gate under a new control
// version. Closing input 0 must leave input 1's contributions on
// both outputs untouched, and closing output 1 must leave output 0
// untouched -- on both engines, in the same steady tick.
void hardCloseIndependence() {
    Matrix m = parityMatrix();
    auto mixer = makeMixer();
    mixer->apply(m);
    sparse_shadow_session::MatrixShadowSession session;
    RecordingSink sink;
    check(session.bind(requestFor(m), 1, period).ok, "hard-close: shadow binds version 1");
    auto ticket = session.currentTicket();
    check(ticket.valid(), "hard-close: v1 bind issues a ticket");

    const Block in0{{0.2f, -0.1f}}, in1{{0.3f, 0.15f}};
    Block warm0{}, warm1{};
    for (unsigned tick = 0; tick < 4; ++tick) {
        Block in0c = in0, in1c = in1;
        in0c.fill(in0[0]);
        in1c.fill(in1[0]);
        tickBoth(*mixer, session, ticket, sink, in0c, in1c, warm0, warm1);
    }
    check(near(warm0[0].l, 0.25f) && near(warm0[0].r, 0.025f) &&
              near(warm1[0].l, 0.2f) && near(warm1[0].r, 0.05f),
          "hard-close: warm steady state on both outputs");

    // Close input 0: shadow mute gate (v2), Mixer zeroed sends.
    std::array<bool, maxInputs> muteIn{};
    muteIn[0] = true;
    const auto preMuteTicket = ticket;
    check(session.bind(requestFor(m, false, muteIn), 2, period).ok,
          "hard-close: shadow input-mute rebind at version 2");
    ticket = session.currentTicket();
    check(ticket.valid() && ticket != preMuteTicket, "hard-close: mute bind issues a new ticket");
    check(session.currentSnapshot() != nullptr && session.currentSnapshot()->edges == 4,
          "hard-close: shadow mute gates the send without removing the edge");
    Matrix closedIn = m;
    closedIn.sends[0][0] = {};
    closedIn.sends[0][1] = {};
    mixer->apply(closedIn);
    Block out0{}, out1{};
    Block in0c, in1c;
    in0c.fill(in0[0]);
    in1c.fill(in1[0]);
    tickBoth(*mixer, session, ticket, sink, in0c, in1c, out0, out1);
    for (const Frame f : out0)
        check(near(f.l, 0.15f) && near(f.r, 0.075f), "hard-close: Mixer output 0 keeps input 1 only");
    for (const Frame f : out1)
        check(near(f.l, 0.15f) && near(f.r, 0.075f), "hard-close: Mixer output 1 keeps input 1 only");
    for (const Frame f : sink.history.back()[0])
        check(near(f.l, 0.15f) && near(f.r, 0.075f), "hard-close: shadow output 0 keeps input 1 only");
    for (const Frame f : sink.history.back()[1])
        check(near(f.l, 0.15f) && near(f.r, 0.075f), "hard-close: shadow output 1 keeps input 1 only");

    // Close output 1: shadow bus mute (v3), Mixer zeroed column.
    // Output 0 must be undisturbed on both engines.
    std::array<bool, maxOutputs> muteOut{};
    muteOut[1] = true;
    const auto postMuteTicket = ticket;
    check(session.bind(requestFor(m, false, muteIn, muteOut), 3, period).ok,
          "hard-close: shadow output-mute rebind at version 3");
    ticket = session.currentTicket();
    check(ticket.valid() && ticket != postMuteTicket, "hard-close: output-mute bind issues a new ticket");
    Matrix closedOut = closedIn;
    closedOut.sends[1][1] = {};
    mixer->apply(closedOut);
    tickBoth(*mixer, session, ticket, sink, in0c, in1c, out0, out1);
    for (const Frame f : out1) check(f.l == 0 && f.r == 0, "hard-close: Mixer output 1 is silent");
    for (const Frame f : sink.history.back()[1])
        check(f.l == 0 && f.r == 0, "hard-close: shadow output 1 is silent");
    for (const Frame f : out0)
        check(near(f.l, 0.15f) && near(f.r, 0.075f), "hard-close: Mixer output 0 unaffected by output-1 close");
    for (const Frame f : sink.history.back()[0])
        check(near(f.l, 0.15f) && near(f.r, 0.075f), "hard-close: shadow output 0 unaffected by output-1 close");
}

// Divergences recorded, not smoothed over: a stopped shadow bind is
// an explicit configuration, not Mixer priming; and the shadow is
// pre-limiter, so it passes peaks the Mixer must limit. The Mixer
// safety behaviour is asserted; equality is asserted nowhere here.
void startupAndOverCeilingAreNotParity() {
    Matrix m = parityMatrix();
    sparse_shadow_session::MatrixShadowSession stopped;
    RecordingSink sink;
    check(stopped.bind(requestFor(m, true), 1, period).ok, "divergence: stopped shadow binds");
    const auto stoppedTicket = stopped.currentTicket();
    check(stoppedTicket.valid(), "divergence: stopped bind issues a ticket");
    Block loud0, loud1;
    loud0.fill({0.2f, -0.1f});
    loud1.fill({0.3f, 0.15f});
    std::array<sparse_exec::ConstChannelBlock, 2> blocks{{
        sparse_exec::ConstChannelBlock{stopped.inputIds()[0],
                                       std::span<const Frame>(loud0)},
        sparse_exec::ConstChannelBlock{stopped.inputIds()[1],
                                       std::span<const Frame>(loud1)},
    }};
    check(stopped.render(stoppedTicket, blocks, sink).published(),
          "divergence: stopped shadow publishes silence");
    for (const Frame f : sink.history.back()[0]) check(f.l == 0 && f.r == 0, "divergence: stopped shadow is silent");
    for (const Frame f : sink.history.back()[1]) check(f.l == 0 && f.r == 0, "divergence: stopped shadow is silent");

    // Over the ceiling on both engines: unity sends, loud inputs.
    Matrix loud = m;
    for (unsigned i = 0; i < 2; ++i)
        for (unsigned j = 0; j < 2; ++j)
            loud.sends[i][j] = {1.0f, 1.0f};
    auto mixer = makeMixer();
    mixer->apply(loud);
    sparse_shadow_session::MatrixShadowSession shadow;
    check(shadow.bind(requestFor(loud), 1, period).ok, "divergence: loud shadow binds");
    const auto loudTicket = shadow.currentTicket();
    check(loudTicket.valid(), "divergence: loud bind issues a ticket");
    Block hot;
    hot.fill({0.9f, 0.9f});
    Block out0{}, out1{};
    for (unsigned tick = 0; tick < 4; ++tick) {
        tickBoth(*mixer, shadow, loudTicket, sink, hot, hot, out0, out1);
        if (tick == 0)
            for (const Frame f : sink.history.back()[0])
                check(near(f.l, 1.8f) && near(f.r, 1.8f),
                      "divergence: shadow passes 1.8 through, un-limited");
    }
    float peak = 0;
    for (const Frame f : out0) peak = std::max({peak, std::abs(f.l), std::abs(f.r)});
    for (const Frame f : out1) peak = std::max({peak, std::abs(f.l), std::abs(f.r)});
    check(peak <= kCeiling + 1e-6f, "divergence: Mixer output stays at or below the ceiling");
    check(peak < 1.8f, "divergence: Mixer actually limited the loud block");
    const Meters meters = mixer->readMeters();
    check(meters.limited[0] && meters.limited[1], "divergence: Mixer limiter flags both outputs");
    std::cout << "startupAndOverCeilingAreNotParity: Mixer peak " << peak
              << " <= ceiling " << kCeiling << " while shadow passed 1.8\n";
}
} // namespace

int main() {
    steadyStateParity();
    hardCloseIndependence();
    startupAndOverCeilingAreNotParity();
    std::cout << "sparse_matrix_native_parity_tests: all checks passed\n"
                 "(steady-state, below-ceiling, symmetric plans only; "
                 "warm-up, slew, start-up and limiter behaviour differ by design)\n";
    return 0;
}
