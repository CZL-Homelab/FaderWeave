// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/mixer.hpp"
#include "audio/interview.hpp"
#include <bit>
#include "audio/latency_alignment.hpp"
#include "audio/listener_delay_session.hpp"
#include "audio/observed_listener_delay_session.hpp"
#include "synthetic_listener_lane_scope.hpp"
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <string_view>
#include <vector>

using namespace fw;

namespace {
using Block = std::array<Frame, period>;

void check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << "Failed: " << message << '\n';
        std::exit(1);
    }
}
bool near(float a, float b) { return std::abs(a - b) < 1e-5f; }

void signalPaths() {
    auto mixer = std::make_unique<Mixer>();
    Matrix s;
    s.inputs = 2;
    s.outputs = 2;
    s.sends[0][0] = {1, 0.5f};
    s.sends[1][0] = {0.5f, 0.25f};
    s.sends[1][1] = {0, 1};
    mixer->apply(s);
    Block voice, playback, headphones, call;
    voice.fill({0.2f, 0.1f});
    playback.fill({0.3f, -0.2f});
    const auto tick = [&] {
        mixer->capture(0, voice);
        mixer->capture(1, playback);
        mixer->render(0, headphones);
        mixer->render(1, call);
    };
    tick();
    check(headphones.back().l == 0, "silent pre-roll");
    tick();
    tick();
    check(headphones.front().l < 0.005f && headphones.front().l > 0, "opening slew");
    tick();
    for (auto frame : headphones) check(near(frame.l, 0.35f) && near(frame.r, 0), "send sum and pan");
    for (auto frame : call) check(near(frame.l, 0) && near(frame.r, -0.2f), "independent bus");
    auto peaks = mixer->readMeters();
    check(near(peaks.inputs[0].l, 0.2f) && near(peaks.outputs[1].r, 0.2f), "stereo peak");
    check(mixer->readMeters().inputs[0].l == 0, "meter reset");
    s.sends[0][0] = {};
    mixer->apply(s);
    tick();
    for (auto frame : headphones) check(near(frame.l, 0.15f), "mute takes effect at next block");
    voice.fill({0.7f, 0.7f});
    for (int i = 0; i < 100; ++i) tick();
    s.sends[0][0] = {1,1};
    mixer->apply(s);
    voice.fill({});
    for (int i = 0; i < 6; ++i) {
        tick();
        for (auto frame : headphones) check(near(frame.l, 0.15f), "no buffered speech after unmute");
    }
    s.sends[1][1] = {};
    mixer->apply(s);
    tick();
    for (auto frame : call) check(frame.l == 0 && frame.r == 0, "bus mute");
    auto closed = s;
    closed.sends[1][0] = {};
    auto combined = s;
    combined.replace(closed);
    combined.replace(s);
    mixer->apply(combined);
    playback.fill({});
    tick();
    for (auto frame : headphones) check(frame.l == 0, "fast mute/unmute drops queued samples");
    playback.fill({0.3f, -0.2f});
    for (int i = 0; i < 5; ++i) tick();
    check(near(headphones.back().l,0.15f), "new samples resume");
    mixer->discontinuity(1);
    tick();
    check(headphones.back().l == 0, "reset after discontinuity");
}


// Approved latency-graph compensations drive two independent Mixer output
// alignments and a separate guest-return output. Pulses captured across
// variable block sizes must land on their exact global frames. A lane change
// clears only its own output alignment: the peer's pending delay ring and the
// guest-return source queue survive and emit on their original frames.
// Device-independent listener-delay R&D has no production wiring. When an
// R&D attempt is unsupported, misbound or over budget, the existing native
// Mixer control and both output delay histories stay authoritative and
// untouched; the raw R&D session preserves its old lane history and the
// observed adapter invalidates only its target lane. Existing synthetic
// guest/return no-duck coverage remains in ducking_tests and is not duplicated.
void rndListenerFailuresPreserveNativeState() {
    using LA = LatencyAlignment;
    using InputId = listener_provenance::InputId;
    using Config = listener_provenance::ListenerConfig;
    using Binding = ListenerDelaySession::EdgeSourceBinding;
    const auto nd = [](unsigned id, LA::NodeClass kind, unsigned proc = 0) {
        return LA::Node{id, kind, LA::Clock{48000, 1}, proc, 0, false};
    };
    const auto delayPlan = [&](unsigned proc) {
        return LA::compute({nd(1, LA::NodeClass::passthrough),
                            nd(2, LA::NodeClass::processing, proc),
                            nd(3, LA::NodeClass::passthrough)},
                           {{1, 3}, {2, 3}});
    };
    const auto bindBoth = [](InputId source) {
        return std::vector<Binding>{{1, 3, source}, {2, 3, source}};
    };
    const auto fanPlan = [&](unsigned joins, unsigned proc) {
        std::vector<LA::Node> nodes{nd(1, LA::NodeClass::passthrough)};
        std::vector<LA::Edge> edges;
        for (unsigned j = 0; j < joins; ++j) {
            const unsigned src = 2 + j, join = 2 + joins + j;
            nodes.push_back(nd(src, LA::NodeClass::processing, proc));
            nodes.push_back(nd(join, LA::NodeClass::passthrough));
            edges.push_back({1, join});
            edges.push_back({src, join});
        }
        return LA::compute(nodes, edges);
    };
    const auto bindJoins = [&](unsigned joins, InputId source) {
        std::vector<Binding> out;
        for (unsigned j = 0; j < joins; ++j)
            out.push_back({1, 2 + joins + j, source});
        return out;
    };

    // Native Mixer: two independent aligned outputs hold pending pulses
    // across the R&D attempts.
    constexpr unsigned alignmentFrames = 37;
    constexpr unsigned pulseInput = 1120;
    constexpr unsigned pulseOutput = pulseInput + 2 * period + alignmentFrames;
    auto mixer = std::make_unique<Mixer>();
    auto bank0 = std::make_unique<SyncBank>();
    auto bank1 = std::make_unique<SyncBank>();
    Matrix native;
    native.inputs = 5;
    native.outputs = 4;
    native.sends[0][0] = {1, 1};
    native.sends[3][1] = {1, 1}; // Guest/return style native send.
    native.alignment[0] = {alignmentFrames, bank0.get()};
    native.alignment[1] = {alignmentFrames, bank1.get()};
    mixer->apply(native);
    const auto nativeUnchanged = [&]() {
        if (native.inputs != 5 || native.outputs != 4) return false;
        for (unsigned i = 0; i < maxInputs; ++i)
            for (unsigned j = 0; j < maxOutputs; ++j) {
                const Frame want = i == 0 && j == 0 ? Frame{1, 1} :
                                   i == 3 && j == 1 ? Frame{1, 1} : Frame{};
                if (native.sends[i][j].l != want.l ||
                    native.sends[i][j].r != want.r)
                    return false;
            }
        return native.alignment[0].frames == alignmentFrames &&
               native.alignment[1].frames == alignmentFrames &&
               native.alignment[0].storage == bank0.get() &&
               native.alignment[1].storage == bank1.get() &&
               !native.alignment[0].reset && !native.alignment[1].reset;
    };

    const auto runRndAttempts = [&]() {
        // Raw R&D session with pending history on both lanes.
        const Config trusted1{1, true, true}, trusted2{2, true, true};
        ListenerDelaySession raw;
        check(raw.configure(0, trusted1, 31, delayPlan(37), bindBoth(InputId::HostMic)) &&
              raw.configure(1, trusted2, 31, delayPlan(11), bindBoth(InputId::HostMic)),
              "raw R&D setup");
        const auto rawT0 = raw.currentTicket(0);
        const auto rawT1 = raw.currentTicket(1);
        const auto rawEpoch0 = raw.epoch(0);
        const auto rawEpoch1 = raw.epoch(1);
        std::vector<Frame> rawPending0(20, Frame{});
        rawPending0[0] = {1.0f, 0.5f};
        check(raw.process(0, rawT0, InputId::HostMic, 1, 3,
                          std::span<const Frame>(rawPending0.data(), rawPending0.size()),
                          std::span<Frame>(rawPending0.data(), rawPending0.size())),
              "raw pending lane 0");
        std::vector<Frame> rawPending1(5, Frame{});
        rawPending1[0] = {0.75f, -0.25f};
        check(raw.process(1, rawT1, InputId::HostMic, 1, 3,
                          std::span<const Frame>(rawPending1.data(), rawPending1.size()),
                          std::span<Frame>(rawPending1.data(), rawPending1.size())),
              "raw pending lane 1");

        // Actual unsupported (mixed clock / compile latency overflow) plans.
        const auto unsupported = LA::compute(
            {LA::Node{1, LA::NodeClass::passthrough, LA::Clock{48000, 1}, 0, 0, false},
             LA::Node{2, LA::NodeClass::passthrough, LA::Clock{44100, 1}, 0, 0, false}},
            {{1, 2}});
        check(!unsupported.ok() && unsupported.problem() == LA::Problem::clockMismatch,
              "unsupported clock plan");
        const auto latencyOverflow = LA::compute(
            {nd(1, LA::NodeClass::processing, 48000),
             nd(2, LA::NodeClass::processing, 48000)}, {{1, 2}});
        check(!latencyOverflow.ok() &&
              latencyOverflow.problem() == LA::Problem::invalidLatency,
              "compile latency overflow");
        // Actual misbound and budget-overflow candidates.
        const std::vector<Binding> missingDelay = {{2, 3, InputId::HostMic}};
        const auto overBudget = fanPlan(11, 10);
        check(overBudget.ok(), "over-budget fixture compiles");

        check(!raw.configure(0, trusted1, 31, unsupported, bindBoth(InputId::HostMic)),
              "raw unsupported rejected");
        check(!raw.configure(0, trusted1, 31, delayPlan(37), missingDelay),
              "raw misbind rejected");
        check(!raw.configure(0, trusted1, 31, overBudget,
                             bindJoins(11, InputId::HostMic)),
              "raw overflow rejected");
        check(raw.configured(0) && raw.configured(1) &&
              raw.epoch(0) == rawEpoch0 && raw.epoch(1) == rawEpoch1 &&
              raw.currentTicket(0) == rawT0 && raw.currentTicket(1) == rawT1,
              "raw fallback keeps lane control");
        std::vector<Frame> rawTail0(32, Frame{});
        std::vector<Frame> rawTail0Out(32, Frame{});
        check(raw.process(0, rawT0, InputId::HostMic, 1, 3, rawTail0, rawTail0Out) &&
              rawTail0Out[17].l == 1.0f && rawTail0Out[17].r == 0.5f,
              "raw lane 0 history preserved");
        std::vector<Frame> rawTail1(64, Frame{});
        std::vector<Frame> rawTail1Out(64, Frame{});
        check(raw.process(1, rawT1, InputId::HostMic, 1, 3, rawTail1, rawTail1Out) &&
              rawTail1Out[6].l == 0.75f && rawTail1Out[6].r == -0.25f,
              "raw lane 1 history preserved");

        // Observed adapter: failures consume the new control versions and
        // invalidate only lane 0; lane 1's ticket/history stays untouched.
        Matrix probe;
        probe.inputs = 5;
        probe.outputs = 4;
        probe.sends[0][0] = {1, 1};
        probe.sends[0][1] = {1, 1};
        ObservedListenerDelaySession observed;
        check(observed.configure(0, 1, probe, trusted1, delayPlan(37),
                                 bindBoth(InputId::HostMic)),
              "observed lane 0 setup");
        check(observed.configure(1, 1, probe, trusted2, delayPlan(11),
                                 bindBoth(InputId::HostMic)),
              "observed lane 1 setup");
        const auto obsT0 = observed.currentTicket(0);
        const auto obsT1 = observed.currentTicket(1);
        const auto obsEpoch1 = observed.epoch(1);
        std::vector<Frame> obsPending0(20, Frame{});
        obsPending0[0] = {1.0f, 0.5f};
        check(observed.process(0, obsT0, InputId::HostMic, 1, 3,
                               std::span<const Frame>(obsPending0.data(), obsPending0.size()),
                               std::span<Frame>(obsPending0.data(), obsPending0.size())),
              "observed pending lane 0");
        std::vector<Frame> obsPending1(5, Frame{});
        obsPending1[0] = {0.75f, -0.25f};
        check(observed.process(1, obsT1, InputId::HostMic, 1, 3,
                               std::span<const Frame>(obsPending1.data(), obsPending1.size()),
                               std::span<Frame>(obsPending1.data(), obsPending1.size())),
              "observed pending lane 1");
        check(!observed.configure(0, 2, probe, trusted1, unsupported,
                                  bindBoth(InputId::HostMic)),
              "observed unsupported rejected");
        check(!observed.configure(0, 3, probe, trusted1, delayPlan(37), missingDelay),
              "observed misbind rejected");
        check(!observed.configure(0, 4, probe, trusted1, overBudget,
                                  bindJoins(11, InputId::HostMic)),
              "observed overflow rejected");
        check(!observed.configured(0) && observed.highestControlVersion(0) == 4,
              "observed target lane invalidated");
        check(observed.configured(1) && observed.currentTicket(1) == obsT1 &&
              observed.epoch(1) == obsEpoch1,
              "observed peer lane preserved");
        std::vector<Frame> obsRefused(8, Frame{9.0f, 9.0f});
        std::vector<Frame> obsImpulse(8, Frame{});
        obsImpulse[0] = {1.0f, 0.5f};
        check(!observed.process(0, obsT0, InputId::HostMic, 1, 3,
                                obsImpulse, obsRefused) &&
              obsRefused[0].l == 9.0f && obsRefused[7].r == 9.0f,
              "observed old lane refused");
        std::vector<Frame> obsTail1(64, Frame{});
        std::vector<Frame> obsTail1Out(64, Frame{});
        check(observed.process(1, obsT1, InputId::HostMic, 1, 3, obsTail1, obsTail1Out) &&
              obsTail1Out[6].l == 0.75f && obsTail1Out[6].r == -0.25f,
              "observed peer history preserved");
        check(nativeUnchanged(), "R&D attempts left native control untouched");

    };

    // Native Mixer output histories survive all R&D attempts and still
    // emit both pending pulses on the exact frame.
    std::vector<unsigned> schedule{480, 480};
    unsigned total = 960;
    while (total < 2300) {
        schedule.push_back(16);
        total += 16;
    }
    unsigned base = 0;
    bool injectedFailures = false;
    for (const unsigned size : schedule) {
        std::vector<Frame> in0(size), in3(size);
        if (pulseInput >= base && pulseInput < base + size) {
            in0[pulseInput - base] = {0.25f, -0.125f};
            in3[pulseInput - base] = {0.5f, 0.25f};
        }
        mixer->capture(0, in0);
        mixer->capture(3, in3);
        std::vector<Frame> out0(size), out1(size);
        mixer->render(0, out0);
        mixer->render(1, out1);
        for (unsigned k = 0; k < size; ++k) {
            const unsigned pos = base + k;
            const Frame want0 = pos == pulseOutput ? Frame{0.25f, -0.125f} : Frame{};
            const Frame want1 = pos == pulseOutput ? Frame{0.5f, 0.25f} : Frame{};
            check(out0[k].l == want0.l && out0[k].r == want0.r, "native lane 0 pulse");
            check(out1[k].l == want1.l && out1[k].r == want1.r, "native lane 1 pulse");
        }
        base += size;
        if (!injectedFailures && base == pulseInput + 2 * period + 16) {
            check(base < pulseOutput, "failure window before emission");
            runRndAttempts();
            check(base < pulseOutput, "R&D attempts did not advance native frames");
            injectedFailures = true;
        }
    }
    check(injectedFailures && base > pulseOutput,
          "native history crossed rejection window");
    check(nativeUnchanged(), "native control still unchanged");
    check(!mixer->readMeters().resyncs, "native resync after R&D rejection");
}

// A structurally changed approved graph on one lane drives a swapped/limited
// native output while the same input also feeds an independent unchanged
// merge output (native + guest return) and a pure guest return output. Dense
// binary-fraction samples are compared sample-for-sample against an explicit
// reference, including the swapped limiter recurrence on the changed lane and
// exact merged values on the untouched lane/outputs. The changed lane drops
// its old delayed history and lands new frames at the replacement delay; the
// untouched outputs remain bit-identical across the plan change.
void plannedMergeSplitLimiterIsolation() {
    using LA = LatencyAlignment;
    using InputId = listener_provenance::InputId;
    using Binding = ListenerDelaySession::EdgeSourceBinding;
    using Scope = synthetic_rnd::SyntheticListenerLaneScope;
    const auto nd = [](unsigned id, LA::NodeClass kind, unsigned proc = 0) {
        return LA::Node{id, kind, LA::Clock{48000, 1}, proc, 0, false};
    };
    const auto joinPlan = [&](unsigned join, unsigned proc) {
        return LA::compute(
            {nd(1, LA::NodeClass::passthrough),
             nd(2, LA::NodeClass::processing, proc),
             nd(join, LA::NodeClass::passthrough)},
            {{1, join}, {2, join}});
    };
    const auto joinBindings = [&](unsigned join) {
        return std::vector<Binding>{
            {1, join, InputId::HostMic}, {2, join, InputId::HostMic}};
    };
    constexpr unsigned lane0Frames = 37;
    constexpr unsigned lane1Frames = 13;
    auto plan0 = joinPlan(3, lane0Frames);
    auto plan1 = joinPlan(5, lane1Frames);
    check(plan0.ok() && plan1.ok(), "merge split initial plans");

    // Replacement graph changes topology (extra processing branch 4 merging
    // at join 3) and yields 29 frames on edge 1->3, while legal zero/
    // different compensations also exist on the new edges.
    auto replacementPlan = LA::compute(
        {nd(1, LA::NodeClass::passthrough),
         nd(2, LA::NodeClass::processing, 29),
         nd(3, LA::NodeClass::passthrough),
         nd(4, LA::NodeClass::processing, 15)},
        {{1, 3}, {2, 3}, {1, 4}, {4, 3}});
    const std::vector<Binding> replacementBindings{
        {1, 3, InputId::HostMic}, {2, 3, InputId::HostMic},
        {1, 4, InputId::HostMic}, {4, 3, InputId::HostMic}};
    unsigned replacementFrames = 0;
    check(replacementPlan.ok() &&
          replacementPlan.compensationFor(1, 3, replacementFrames) ==
              LA::Plan::Lookup::legal &&
          replacementFrames == 29,
          "replacement merged graph delay");

    // Same-input split plus real Mixer independent return: input 0 feeds
    // output 0 (swapped/limited lane) and output 1 (unchanged lane merge with
    // guest input 3); output 2 is a pure native guest-return path.
    Matrix mix;
    mix.inputs = 5;
    mix.outputs = 4;
    mix.sends[0][0] = {1.0f, 1.0f};
    mix.sends[0][1] = {0.25f, 0.25f};
    mix.sends[3][1] = {0.5f, 0.25f};
    mix.sends[3][2] = {1.0f, 1.0f};
    mix.modes[0] = BusMode::swap;

    ObservedListenerDelaySession session;
    Scope l1(1, session, 0), l2(2, session, 1);
    check(l1.beginClock() && l2.beginClock(), "merge split clocks");
    check(l1.configureApproved(1, mix, plan0, joinBindings(3)),
          "merge split lane 0 plan");
    check(l2.configureApproved(1, mix, plan1, joinBindings(5)),
          "merge split lane 1 plan");
    const auto receipt0 = l1.planReceipt();
    const auto receipt1 = l2.planReceipt();
    check(receipt0.valid() && receipt1.valid(), "merge split receipts");

    auto bank0 = std::make_unique<SyncBank>();
    auto bank1 = std::make_unique<SyncBank>();
    check(l1.projectNativeAlignment(mix, receipt0, 0, 1, 3, bank0.get()),
          "merge split native lane 0 projection");
    check(l2.projectNativeAlignment(mix, receipt1, 1, 1, 5, bank1.get()),
          "merge split native lane 1 projection");
    mix.alignment[2] = {0, nullptr, false};
    check(mix.alignment[0].frames == lane0Frames &&
          mix.alignment[1].frames == lane1Frames,
          "merge split native alignments");
    auto mixer = std::make_unique<Mixer>();
    mixer->apply(mix);
    // Projection marks its output for one fresh history; a later apply of
    // this Matrix must not clear the untouched peer/return outputs again.
    for (auto& alignment : mix.alignment) alignment.reset = false;

    constexpr unsigned lookahead = 2 * period;
    constexpr float ceiling = 0.89125094f;
    const auto hostAt = [](unsigned n) -> Frame {
        const int l = static_cast<int>((n * 37u + 11u) % 251u) - 125;
        const int r = static_cast<int>((n * 53u + 7u) % 241u) - 120;
        return {static_cast<float>(l) / 512.0f,
                static_cast<float>(r) / 512.0f};
    };
    const auto guestAt = [](unsigned n) -> Frame {
        const int l = static_cast<int>((n * 29u + 3u) % 181u) - 90;
        const int r = static_cast<int>((n * 17u + 5u) % 191u) - 95;
        return {static_cast<float>(l) / 1024.0f,
                static_cast<float>(r) / 1024.0f};
    };

    // Three full-period zero blocks finish the initial Timeline lookahead
    // and slew ramp before any nonzero sample enters the reference stream.
    constexpr unsigned preRoll = 3 * period;
    std::vector<unsigned> schedule{480, 480, 480};
    const unsigned pattern[] = {17, 127, 1, 233, 480, 61, 311, 7, 180, 43, 2, 480};
    unsigned total = preRoll, nextPattern = 0;
    while (total < 6500) {
        const unsigned size = pattern[nextPattern++ % (sizeof(pattern) / sizeof(pattern[0]))];
        schedule.push_back(size);
        total += size;
    }
    unsigned changeFrame = 0;
    for (unsigned base = 0, index = 0; index < schedule.size(); ++index) {
        const unsigned next = base + schedule[index];
        if (changeFrame == 0 && next >= 3000) {
            changeFrame = next;
            break;
        }
        base = next;
    }
    const unsigned spikeInput = changeFrame + period + 17;
    const unsigned spikePos = spikeInput + lookahead + replacementFrames;
    const auto hostInput = [&](unsigned n) -> Frame {
        if (n == spikeInput) return {0.95f, 0.25f};
        return n < preRoll ? Frame{} : hostAt(n);
    };
    const auto guestInput = [&](unsigned n) -> Frame {
        return n < preRoll ? Frame{} : guestAt(n);
    };
    check(changeFrame > 2500 && changeFrame < spikeInput &&
          total > spikePos + 200,
          "merge split schedule bounds");

    float limitedGain = 1.0f;
    unsigned base = 0;
    bool changed = false;
    for (const unsigned size : schedule) {
        std::vector<Frame> in0(size), in3(size);
        for (unsigned k = 0; k < size; ++k) {
            const unsigned n = base + k;
            in0[k] = hostInput(n);
            in3[k] = guestInput(n);
        }
        mixer->capture(0, in0);
        mixer->capture(3, in3);
        std::array<std::vector<Frame>, 3> outputs{
            std::vector<Frame>(size), std::vector<Frame>(size), std::vector<Frame>(size)};
        for (unsigned output = 0; output < 3; ++output)
            mixer->render(output, outputs[output]);
        for (unsigned k = 0; k < size; ++k) {
            const unsigned pos = base + k;

            // Output 0: split path, swapped then limited. Old 37-frame lane
            // history must not replay after the 29-frame graph replacement.
            Frame want0{};
            if (!changed) {
                if (pos >= lookahead + lane0Frames)
                    want0 = hostInput(pos - lookahead - lane0Frames);
            } else {
                if (pos >= changeFrame + replacementFrames)
                    want0 = hostInput(pos - lookahead - replacementFrames);
            }
            std::swap(want0.l, want0.r);
            const float peak = std::max(std::abs(want0.l), std::abs(want0.r));
            const float wanted = peak > ceiling ? ceiling / peak : 1.0f;
            limitedGain = std::min(wanted, limitedGain + (1.0f - limitedGain) * 0.000208f);
            want0.l *= limitedGain;
            want0.r *= limitedGain;
            check(outputs[0][k].l == want0.l && outputs[0][k].r == want0.r,
                  "merge split changed lane frame and limited value");

            // Output 1: unchanged lane 1 merged with the guest return.
            Frame want1{};
            if (pos >= lookahead + lane1Frames) {
                const unsigned n = pos - lookahead - lane1Frames;
                want1.add(hostInput(n), {0.25f, 0.25f});
                want1.add(guestInput(n), {0.5f, 0.25f});
            }
            check(outputs[1][k].l == want1.l && outputs[1][k].r == want1.r,
                  "merge split untouched lane and guest return bit-exact");

            // Output 2: independent native guest return at zero alignment.
            Frame want2{};
            if (pos >= lookahead) want2 = guestInput(pos - lookahead);
            check(outputs[2][k].l == want2.l && outputs[2][k].r == want2.r,
                  "merge split pure guest return bit-exact");
        }
        base += size;
        if (base == changeFrame && !changed) {
            check(l1.configureApproved(2, mix, replacementPlan, replacementBindings),
                  "merge split reconfiguration");
            const auto receipt0b = l1.planReceipt();
            const auto receipt1b = l2.planReceipt();
            check(receipt0b.valid() && receipt0b.planOwner != receipt0.planOwner &&
                  receipt1b == receipt1,
                  "merge split lane 0 receipt replaced, lane 1 preserved");
            check(l1.projectNativeAlignment(mix, receipt0b, 0, 1, 3, bank0.get()) &&
                  mix.alignment[0].frames == replacementFrames &&
                  mix.alignment[1].frames == lane1Frames &&
                  mix.alignment[1].storage == bank1.get() &&
                  !mix.alignment[1].reset && !mix.alignment[2].reset,
                  "merge split native target-only update");
            mixer->apply(mix);
            for (auto& alignment : mix.alignment) alignment.reset = false;
            changed = true;
        }
    }
    check(changed && base == total && base > spikePos + 100,
          "merge split coverage");
    check(!mixer->readMeters().resyncs, "merge split no native resync");
}

// Chained-join approved graph projected into real Mixer outputs: a dry edge
// compensated at the first join lands exactly on the native maxSyncFrames
// bound; the already-compensated edge at the second join is legal zero and is
// not delayed twice; an independent return edge uses its own compensation.
// Re-projecting the same edge/output replaces (never accumulates) the native
// alignment. One frame beyond maxSyncFrames is refused without changing the
// caller's Matrix.
void plannedNativeMaxAndChainedScope() {
    using LA = LatencyAlignment;
    using InputId = listener_provenance::InputId;
    using Binding = ListenerDelaySession::EdgeSourceBinding;
    using Scope = synthetic_rnd::SyntheticListenerLaneScope;
    const auto nd = [](unsigned id, LA::NodeClass kind, unsigned proc = 0) {
        return LA::Node{id, kind, LA::Clock{48000, 1}, proc, 0, false};
    };
    const auto chainedPlan = [&](unsigned first) {
        return LA::compute(
            {nd(1, LA::NodeClass::passthrough),
             nd(2, LA::NodeClass::processing, first),
             nd(3, LA::NodeClass::passthrough),
             nd(4, LA::NodeClass::processing, 37),
             nd(5, LA::NodeClass::passthrough)},
            {{1, 3}, {2, 3}, {3, 5}, {4, 5}});
    };
    const std::vector<Binding> bindings{
        {1, 3, InputId::HostMic}, {2, 3, InputId::HostMic},
        {3, 5, InputId::HostMic}, {4, 5, InputId::HostMic}};
    const auto plan = chainedPlan(maxSyncFrames);
    unsigned frames = 0;
    check(plan.ok() &&
          plan.compensationFor(1, 3, frames) == LA::Plan::Lookup::legal &&
          frames == maxSyncFrames,
          "chained plan first join at max sync");
    check(plan.compensationFor(2, 3, frames) == LA::Plan::Lookup::legal &&
          frames == 0, "chained plan processing branch zero");
    check(plan.compensationFor(3, 5, frames) == LA::Plan::Lookup::legal &&
          frames == 0, "chained plan already-compensated edge zero");
    check(plan.compensationFor(4, 5, frames) == LA::Plan::Lookup::legal &&
          frames == maxSyncFrames - 37,
          "chained plan independent return compensation");

    Matrix mix;
    mix.inputs = 5;
    mix.outputs = 4;
    mix.sends[0][0] = {1, 1};
    mix.sends[0][1] = {1, 1};
    mix.sends[3][1] = {1, 1};
    mix.sends[3][2] = {1, 1};

    ObservedListenerDelaySession session;
    Scope lane(1, session, 0);
    check(lane.beginClock() &&
          lane.configureApproved(1, mix, plan, bindings),
          "chained approved lane");
    const auto receipt = lane.planReceipt();
    check(receipt.valid(), "chained receipt");
    auto bank0 = std::make_unique<SyncBank>();
    auto bank2 = std::make_unique<SyncBank>();
    check(lane.projectNativeAlignment(mix, receipt, 0, 1, 3, bank0.get()) &&
          lane.projectNativeAlignment(mix, receipt, 0, 1, 3, bank0.get()) &&
          mix.alignment[0].frames == maxSyncFrames &&
          mix.alignment[0].storage == bank0.get() &&
          mix.alignment[0].reset,
          "native max projection is idempotent");
    // Same output first receives the 12000-frame edge, then the chained zero
    // edge: replacement must not retain or add the old compensation.
    auto bankForReplace = std::make_unique<SyncBank>();
    check(lane.projectNativeAlignment(mix, receipt, 1, 1, 3, bankForReplace.get()) &&
          lane.projectNativeAlignment(mix, receipt, 1, 3, 5, nullptr) &&
          lane.projectNativeAlignment(mix, receipt, 1, 3, 5, nullptr) &&
          mix.alignment[1].frames == 0 &&
          mix.alignment[1].storage == nullptr &&
          mix.alignment[1].reset,
          "chained zero edge replaces prior alignment");
    check(lane.projectNativeAlignment(mix, receipt, 2, 4, 5, bank2.get()) &&
          mix.alignment[2].frames == maxSyncFrames - 37 &&
          mix.alignment[2].storage == bank2.get(),
          "independent return projection");

    auto mixer = std::make_unique<Mixer>();
    mixer->apply(mix);
    constexpr unsigned lookahead = 2 * period;
    constexpr unsigned hostInput = 4 * period + 17;
    constexpr unsigned guestInput = 4 * period + 109;
    const unsigned hostOut0 = hostInput + lookahead + maxSyncFrames;
    const unsigned hostOut1 = hostInput + lookahead;
    const unsigned guestOut1 = guestInput + lookahead;
    const unsigned guestOut2 = guestInput + lookahead + maxSyncFrames - 37;
    unsigned total = 0;
    for (unsigned block = 0; block < 36; ++block) {
        std::vector<Frame> in0(period), in3(period);
        if (hostInput >= total && hostInput < total + period)
            in0[hostInput - total] = {0.25f, -0.125f};
        if (guestInput >= total && guestInput < total + period)
            in3[guestInput - total] = {0.5f, 0.25f};
        mixer->capture(0, in0);
        mixer->capture(3, in3);
        std::array<std::vector<Frame>, 3> outputs{
            std::vector<Frame>(period), std::vector<Frame>(period),
            std::vector<Frame>(period)};
        for (unsigned output = 0; output < 3; ++output)
            mixer->render(output, outputs[output]);
        for (unsigned k = 0; k < period; ++k) {
            const unsigned pos = total + k;
            const Frame want0 = pos == hostOut0 ? Frame{0.25f, -0.125f} : Frame{};
            const Frame want1 = pos == hostOut1 ? Frame{0.25f, -0.125f} :
                                pos == guestOut1 ? Frame{0.5f, 0.25f} : Frame{};
            const Frame want2 = pos == guestOut2 ? Frame{0.5f, 0.25f} : Frame{};
            check(outputs[0][k].l == want0.l && outputs[0][k].r == want0.r,
                  "max native output exact frame");
            check(outputs[1][k].l == want1.l && outputs[1][k].r == want1.r,
                  "chained zero edge merge exact frame");
            check(outputs[2][k].l == want2.l && outputs[2][k].r == want2.r,
                  "independent return exact frame");
        }
        total += period;
    }
    check(total > guestOut2 + period && !mixer->readMeters().resyncs,
          "chained native coverage and no resync");

    // One frame beyond the native bound is approved by the R&D lane but
    // refused for projection, leaving the caller's Matrix untouched.
    const auto overPlan = chainedPlan(maxSyncFrames + 1);
    check(overPlan.ok() &&
          overPlan.compensationFor(1, 3, frames) == LA::Plan::Lookup::legal &&
          frames == maxSyncFrames + 1,
          "over native bound graph");
    Matrix over = mix;
    auto bank3 = std::make_unique<SyncBank>();
    over.outputs = 4;
    over.alignment[3] = {7, bank3.get(), false};
    const auto overBefore = over;
    ObservedListenerDelaySession overSession;
    Scope overLane(1, overSession, 0);
    check(overLane.beginClock() &&
          overLane.configureApproved(1, over, overPlan, bindings),
          "over-bound plan approved in r&d");
    check(!overLane.projectNativeAlignment(over, overLane.planReceipt(), 3, 1, 3,
                                           bank3.get()),
          "over native bound projection refused");
    check(over.alignment[3].frames == overBefore.alignment[3].frames &&
          over.alignment[3].storage == overBefore.alignment[3].storage &&
          !over.alignment[3].reset,
          "over bound refusal left matrix untouched");
}

// Approved-plan R&D failures classify unsupported graph, unsupported clock,
// unsupported observed provenance/device and compensation budget distinctly,
// consume the attempted version and fail the target lane closed. The native
// Mixer Matrix, its two aligned lane outputs and the guest-return queue are
// never modified by those R&D rejections; their pending pulses still land on
// the exact native frames, so fallback is the existing native path itself,
// not a synthetic R&D authorization.
void approvedPlanFailureKeepsNativeFallback() {
    using LA = LatencyAlignment;
    using InputId = listener_provenance::InputId;
    using Config = listener_provenance::ListenerConfig;
    using Binding = ListenerDelaySession::EdgeSourceBinding;
    using Scope = synthetic_rnd::SyntheticListenerLaneScope;
    const auto nd = [](unsigned id, LA::NodeClass kind, unsigned proc = 0) {
        return LA::Node{id, kind, LA::Clock{48000, 1}, proc, 0, false};
    };
    const auto joinPlan = [&](unsigned join, unsigned proc) {
        return LA::compute(
            {nd(1, LA::NodeClass::passthrough),
             nd(2, LA::NodeClass::processing, proc),
             nd(join, LA::NodeClass::passthrough)},
            {{1, join}, {2, join}});
    };
    const auto joinBindings = [&](unsigned join) {
        return std::vector<Binding>{
            {1, join, InputId::HostMic}, {2, join, InputId::HostMic}};
    };
    const auto fanPlan = [&](unsigned joins, unsigned proc) {
        std::vector<LA::Node> nodes{nd(1, LA::NodeClass::passthrough)};
        std::vector<LA::Edge> edges;
        for (unsigned j = 0; j < joins; ++j) {
            const unsigned src = 2 + j, join = 2 + joins + j;
            nodes.push_back(nd(src, LA::NodeClass::processing, proc));
            nodes.push_back(nd(join, LA::NodeClass::passthrough));
            edges.push_back({1, join});
            edges.push_back({src, join});
        }
        return LA::compute(nodes, edges);
    };
    const auto bindJoins = [&](unsigned joins) {
        std::vector<Binding> out;
        for (unsigned j = 0; j < joins; ++j)
            out.push_back({1, 2 + joins + j, InputId::HostMic});
        return out;
    };

    constexpr unsigned lane0Frames = 37;
    constexpr unsigned lane1Frames = 13;
    Matrix matrix;
    matrix.inputs = 5;
    matrix.outputs = 4;
    matrix.sends[0][0] = {1, 1};
    matrix.sends[0][1] = {1, 1};
    matrix.sends[3][2] = {1, 1};
    ObservedListenerDelaySession session;
    Scope l1(1, session, 0), l2(2, session, 1);
    check(l1.beginClock() && l2.beginClock(), "fallback clocks");
    const auto plan0 = joinPlan(3, lane0Frames);
    const auto plan1 = joinPlan(5, lane1Frames);
    check(plan0.ok() && plan1.ok(), "fallback valid plans");
    check(l1.configureApproved(1, matrix, plan0, joinBindings(3)),
          "fallback lane 0 plan");
    check(l2.configureApproved(1, matrix, plan1, joinBindings(5)),
          "fallback lane 1 plan");
    const auto receipt0 = l1.planReceipt();
    const auto receipt1 = l2.planReceipt();
    const auto ticket1 = l2.laneTicket();
    const auto epoch1 = session.epoch(1);
    check(receipt0.valid() && receipt1.valid(), "fallback receipts");

    auto bank0 = std::make_unique<SyncBank>();
    auto bank1 = std::make_unique<SyncBank>();
    check(l1.projectNativeAlignment(matrix, receipt0, 0, 1, 3, bank0.get()),
          "fallback native lane 0 projection");
    check(l2.projectNativeAlignment(matrix, receipt1, 1, 1, 5, bank1.get()),
          "fallback native lane 1 projection");
    matrix.alignment[2] = {0, nullptr, false};
    for (auto& alignment : matrix.alignment) alignment.reset = false;
    const auto nativeSnapshot = matrix;
    auto mixer = std::make_unique<Mixer>();
    mixer->apply(matrix);

    constexpr unsigned lookahead = 2 * period;
    constexpr unsigned pulseSource = 1450;
    constexpr unsigned guestSource = 1500;
    constexpr unsigned output0Pulse = pulseSource + lookahead + lane0Frames; // 2447.
    constexpr unsigned output1Pulse = pulseSource + lookahead + lane1Frames; // 2423.
    constexpr unsigned guestPulse = guestSource + lookahead;                 // 2460.
    constexpr unsigned failureBase = 2420;
    check(output1Pulse > failureBase && output0Pulse > failureBase &&
          guestPulse > failureBase, "fallback failure window before emission");

    std::vector<unsigned> schedule{480, 480};
    while (schedule.size() < 2 + 73 + 20) schedule.push_back(20);
    unsigned total = 960 + (static_cast<unsigned>(schedule.size()) - 2) * 20;
    check(total > guestPulse + 200, "fallback schedule coverage");

    const auto nativeUnchanged = [&]() {
        for (unsigned i = 0; i < maxInputs; ++i)
            for (unsigned j = 0; j < maxOutputs; ++j)
                if (nativeSnapshot.sends[i][j].l != matrix.sends[i][j].l ||
                    nativeSnapshot.sends[i][j].r != matrix.sends[i][j].r)
                    return false;
        return matrix.alignment[0].frames == lane0Frames &&
               matrix.alignment[0].storage == bank0.get() &&
               matrix.alignment[1].frames == lane1Frames &&
               matrix.alignment[1].storage == bank1.get() &&
               matrix.alignment[2].frames == 0 &&
               matrix.alignment[2].storage == nullptr;
    };

    unsigned base = 0;
    bool injected = false;
    for (const unsigned size : schedule) {
        std::vector<Frame> in0(size), in3(size);
        if (pulseSource >= base && pulseSource < base + size)
            in0[pulseSource - base] = {0.25f, -0.125f};
        if (guestSource >= base && guestSource < base + size)
            in3[guestSource - base] = {0.5f, 0.25f};
        mixer->capture(0, in0);
        mixer->capture(3, in3);
        std::array<std::vector<Frame>, 3> outputs{
            std::vector<Frame>(size), std::vector<Frame>(size), std::vector<Frame>(size)};
        for (unsigned output = 0; output < 3; ++output)
            mixer->render(output, outputs[output]);
        for (unsigned k = 0; k < size; ++k) {
            const unsigned pos = base + k;
            const Frame want0 = pos == output0Pulse ? Frame{0.25f, -0.125f} : Frame{};
            const Frame want1 = pos == output1Pulse ? Frame{0.25f, -0.125f} : Frame{};
            const Frame want2 = pos == guestPulse ? Frame{0.5f, 0.25f} : Frame{};
            check(outputs[0][k].l == want0.l && outputs[0][k].r == want0.r,
                  "fallback native lane 0 pulse");
            check(outputs[1][k].l == want1.l && outputs[1][k].r == want1.r,
                  "fallback native lane 1 pulse");
            check(outputs[2][k].l == want2.l && outputs[2][k].r == want2.r,
                  "fallback native guest pulse");
        }
        base += size;
        if (base == failureBase && !injected) {
            // Attempts from unsupported graph, clock, observed provenance and
            // compensation budget all reject without mutating native config.
            const auto cycle = LA::compute(
                {nd(1, LA::NodeClass::passthrough), nd(2, LA::NodeClass::passthrough)},
                {{1, 2}, {2, 1}});
            const auto mismatch = LA::compute(
                {LA::Node{1, LA::NodeClass::passthrough, LA::Clock{48000, 1}, 0, 0, false},
                 LA::Node{2, LA::NodeClass::passthrough, LA::Clock{44100, 1}, 0, 0, false}},
                {{1, 2}});
            const auto overBudget = fanPlan(11, 10);
            check(cycle.problem() == LA::Problem::cycle &&
                  mismatch.problem() == LA::Problem::clockMismatch &&
                  overBudget.ok() && overBudget.compensations().size() == 11,
                  "fallback failure fixtures");
            struct Attempt {
                unsigned version;
                const LA::Plan* plan;
                std::vector<Binding> bindings;
                ListenerDelaySession::ConfigureProblem inner;
            };
            const std::array<Attempt, 3> attempts{{
                {2, &cycle, joinBindings(3),
                 ListenerDelaySession::ConfigureProblem::invalidPlan},
                {4, &mismatch, joinBindings(3),
                 ListenerDelaySession::ConfigureProblem::unsupportedClock},
                {6, &overBudget, bindJoins(11),
                 ListenerDelaySession::ConfigureProblem::bankRejected},
            }};
            for (const auto& attempt : attempts) {
                if (!session.configured(0)) {
                    check(l1.configureApproved(attempt.version - 1, matrix, plan0,
                                               joinBindings(3)),
                          "fallback target reactivated under newer version");
                }
                const auto estimate = session.estimateConfigure(
                    0, attempt.version, matrix, Config{1, true, true},
                    *attempt.plan, attempt.bindings);
                check(!estimate.ok() &&
                      estimate.problem ==
                          ObservedListenerDelaySession::EstimateProblem::laneRejected &&
                      estimate.lane.problem == attempt.inner,
                      "fallback estimate failure code");
                check(session.configured(0),
                      "fallback target active before rejection");
                check(!l1.configureApproved(attempt.version, matrix, *attempt.plan,
                                            attempt.bindings),
                      "fallback approved rejection");
                unsigned staleFrames = 0;
                check(!session.configured(0) && !l1.planReceipt().valid() &&
                      session.highestControlVersion(0) == attempt.version &&
                      !l1.compensation(receipt0, 1, 3, staleFrames),
                      "fallback target fail-closed and version consumed");
                // Untrusted observed config is the fail-closed provenance
                // refusal; no device shape or fake authorization is created.
                const auto untrusted = session.estimateConfigure(
                    0, attempt.version + 10, matrix, Config{1, false, true},
                    plan0, joinBindings(3));
                check(!untrusted.ok() &&
                      untrusted.problem ==
                          ObservedListenerDelaySession::EstimateProblem::observedMaskRefused,
                      "fallback provenance refusal code");
                check(!l1.projectNativeAlignment(matrix, receipt0, 0, 1, 3,
                                                bank0.get()),
                      "fallback stale native projection refused");
                check(nativeUnchanged(), "fallback native control untouched");
                check(session.configured(1) && session.currentTicket(1) == ticket1 &&
                      session.epoch(1) == epoch1 && l2.planReceipt() == receipt1,
                      "fallback peer lane preserved");
            }
            check(!l1.projectNativeAlignment(matrix, receipt0, 0, 1, 3,
                                            bank0.get()),
                  "fallback old receipt still refused");
            injected = true;
        }
    }
    check(injected && base == total, "fallback coverage");
    check(!mixer->readMeters().resyncs, "fallback native resync");
    check(nativeUnchanged(), "fallback final native control");
}

// One approved small graph is staged atomically onto three active native
// outputs from a single receipt: two independent joins with different hard
// delays (37 and 11 frames) plus a downstream zero edge whose upstream join
// is already compensated, so it must not delay twice. A fourth output stays
// an unaligned guest-return path. Arbitrary continuous block sizes drive
// real Mixer playback with impulses and dense host voices; the listener
// guest monitor is exercised through renderDucked, where a strong self
// phone input and the untrusted OBS return are absent from its isolated
// column and therefore cannot self-duck or leak into the guest return.
void plannedStagedMultiOutputPlayback() {
    using LA = LatencyAlignment;
    using InputId = listener_provenance::InputId;
    using Binding = ListenerDelaySession::EdgeSourceBinding;
    using Scope = synthetic_rnd::SyntheticListenerLaneScope;
    const auto nd = [](unsigned id, LA::NodeClass kind, unsigned proc = 0) {
        return LA::Node{id, kind, LA::Clock{48000, 1}, proc, 0, false};
    };
    const auto plan = LA::compute(
        {nd(1, LA::NodeClass::passthrough),
         nd(2, LA::NodeClass::processing, 37),
         nd(3, LA::NodeClass::passthrough),
         nd(4, LA::NodeClass::processing, 11),
         nd(5, LA::NodeClass::passthrough),
         nd(6, LA::NodeClass::passthrough)},
        {{1, 3}, {2, 3}, {1, 5}, {4, 5}, {3, 6}, {4, 6}});
    unsigned frames = 0;
    check(plan.ok() &&
          plan.compensationFor(1, 3, frames) == LA::Plan::Lookup::legal &&
          frames == 37, "staged playback first independent join");
    check(plan.compensationFor(1, 5, frames) == LA::Plan::Lookup::legal &&
          frames == 11, "staged playback second independent join");
    check(plan.compensationFor(3, 6, frames) == LA::Plan::Lookup::legal &&
          frames == 0, "staged playback chained join does not repeat delay");
    check(plan.compensationFor(4, 6, frames) == LA::Plan::Lookup::legal &&
          frames == 26, "staged playback chained sibling compensation");
    const std::vector<Binding> bindings{
        {1, 3, InputId::HostMic}, {2, 3, InputId::HostMic},
        {1, 5, InputId::HostMic}, {4, 5, InputId::HostMic},
        {3, 6, InputId::HostMic}, {4, 6, InputId::HostMic}};

    Matrix mix;
    mix.inputs = 5;
    mix.outputs = 4;
    mix.sends[0][0] = {1, 1};       // Host voice -> delayed output 0.
    mix.sends[0][1] = {1, 1};       // Host voice -> delayed output 1.
    mix.sends[1][1] = {1, 1};       // Phone guest appears on host/peer mix.
    mix.sends[0][2] = {1, 1};       // Listener 3 monitor: host voice key.
    mix.sends[4][2] = {1, 1};       // Listener 3 monitor: player.
    mix.sends[3][3] = {1, 1};       // Native unaligned guest/OBS return.

    ObservedListenerDelaySession session;
    Scope lane(3, session, 0);
    check(lane.beginClock() && lane.configureApproved(1, mix, plan, bindings),
          "staged playback approved listener plan");
    const auto receipt = lane.planReceipt();
    auto bank0 = std::make_unique<SyncBank>();
    auto bank1 = std::make_unique<SyncBank>();
    const Scope::NativeAlignmentTarget targets[]{
        {0, 1, 3, bank0.get()},
        {1, 1, 5, bank1.get()},
        {2, 3, 6, nullptr}};
    check(receipt.valid() &&
          lane.projectNativeAlignments(mix, receipt, targets),
          "staged playback commits all plan targets together");
    check(mix.alignment[0].frames == 37 &&
          mix.alignment[0].storage == bank0.get() &&
          mix.alignment[0].reset &&
          mix.alignment[1].frames == 11 &&
          mix.alignment[1].storage == bank1.get() &&
          mix.alignment[1].reset &&
          mix.alignment[2].frames == 0 &&
          mix.alignment[2].storage == nullptr &&
          mix.alignment[2].reset &&
          mix.alignment[3].frames == 0 &&
          mix.alignment[3].storage == nullptr &&
          !mix.alignment[3].reset,
          "staged playback native alignments match plan targets");
    auto mixer = std::make_unique<Mixer>();
    mixer->apply(mix);
    for (auto& alignment : mix.alignment) alignment.reset = false;

    constexpr unsigned lookahead = 2 * period;
    constexpr unsigned hostStart = 4 * period + 100;
    constexpr unsigned hostBurst = 700;
    constexpr unsigned playerPulse = hostStart + 600;
    constexpr unsigned selfPulse = hostStart + 850;
    constexpr unsigned obsPulse = 5 * period + 73;
    const auto hostAt = [&](unsigned n) -> Frame {
        if (n < hostStart || n >= hostStart + hostBurst) return {};
        return (n & 1u) ? Frame{0.25f, -0.125f} : Frame{-0.25f, 0.125f};
    };
    const auto selfAt = [&](unsigned n) -> Frame {
        return n == selfPulse ? Frame{0.75f, 0.25f} : Frame{};
    };
    const auto obsAt = [&](unsigned n) -> Frame {
        return n == obsPulse ? Frame{-0.5f, 0.75f} : Frame{};
    };
    const auto playerAt = [&](unsigned n) -> Frame {
        return n == playerPulse ? Frame{0.5f, -0.25f} : Frame{};
    };

    std::vector<unsigned> schedule{480, 480};
    const unsigned pattern[]{17, 127, 1, 233, 480, 61, 311, 7, 180, 43, 2, 480};
    unsigned total = 960;
    for (unsigned index = 0; total < 5000; ++index) {
        const unsigned size = pattern[index % (sizeof(pattern) / sizeof(pattern[0]))];
        schedule.push_back(size);
        total += size;
    }
    check(total > selfPulse + lookahead + 11 + period &&
          total > playerPulse + lookahead + period,
          "staged playback segmented schedule coverage");

    audition::MusicDuck duck(3);
    unsigned base = 0;
    for (const unsigned size : schedule) {
        std::vector<Frame> in0(size), in1(size), in3(size), in4(size);
        for (unsigned k = 0; k < size; ++k) {
            const unsigned n = base + k;
            in0[k] = hostAt(n);
            in1[k] = selfAt(n);
            in3[k] = obsAt(n);
            in4[k] = playerAt(n);
        }
        mixer->capture(0, in0);
        mixer->capture(1, in1);
        mixer->capture(3, in3);
        mixer->capture(4, in4);
        std::array<std::vector<Frame>, 4> outputs{
            std::vector<Frame>(size), std::vector<Frame>(size),
            std::vector<Frame>(size), std::vector<Frame>(size)};
        mixer->render(0, outputs[0]);
        mixer->render(1, outputs[1]);
        check(mixer->renderDucked(2, outputs[2], duck),
              "staged playback guest monitor duck render");
        mixer->render(3, outputs[3]);
        for (unsigned k = 0; k < size; ++k) {
            const unsigned pos = base + k;
            Frame want0{}, want1{}, want2{}, want3{};
            if (pos >= lookahead + 37)
                want0 = hostAt(pos - lookahead - 37);
            if (pos >= lookahead + 11) {
                const unsigned n = pos - lookahead - 11;
                want1.add(hostAt(n), {1, 1});
                want1.add(selfAt(n), {1, 1});
            }
            if (pos >= lookahead) {
                const unsigned n = pos - lookahead;
                want2 = hostAt(n);
                want3 = obsAt(n);
                if (n == playerPulse) {
                    const Frame extra{outputs[2][k].l - want2.l,
                                      outputs[2][k].r - want2.r};
                    const float gainL = extra.l / 0.5f;
                    const float gainR = extra.r / -0.25f;
                    check(extra.l > 0.1f && extra.l < 0.4f &&
                          std::abs(gainL - gainR) < 1e-5f &&
                          gainL > 0.25f && gainL < 0.8f,
                          "ducked player pulse scaled by active sidechain");
                    want2 = outputs[2][k];
                }
            }
            check(outputs[0][k].l == want0.l && outputs[0][k].r == want0.r,
                  "staged playback output 0 37-frame delay exact");
            check(outputs[1][k].l == want1.l && outputs[1][k].r == want1.r,
                  "staged playback output 1 11-frame delay exact");
            check(outputs[2][k].l == want2.l && outputs[2][k].r == want2.r,
                  "staged playback guest monitor non-self exact");
            check(outputs[3][k].l == want3.l && outputs[3][k].r == want3.r,
                  "staged playback native guest return exact");
        }
        base += size;
    }
    check(base == total && duck.reduction() > 1.0,
          "staged playback active isolation and sidechain");
    check(!mixer->readMeters().resyncs, "staged playback no resync");
}

void plannedOutputAlignment() {
    using LA = LatencyAlignment;
    const auto graph = [](unsigned first, unsigned second) {
        const auto nd = [](unsigned id, LA::NodeClass kind, unsigned proc = 0) {
            return LA::Node{id, kind, LA::Clock{48000, 1}, proc, 0, false};
        };
        return LA::compute(
            {nd(1, LA::NodeClass::passthrough), nd(2, LA::NodeClass::processing, first),
             nd(3, LA::NodeClass::processing, second), nd(4, LA::NodeClass::passthrough),
             nd(5, LA::NodeClass::passthrough)},
            {{1, 4}, {2, 4}, {1, 5}, {3, 5}});
    };
    const auto plan = graph(37, 13);
    unsigned lane0Frames = 0, lane1Frames = 0;
    check(plan.ok() &&
          plan.compensationFor(1, 4, lane0Frames) == LA::Plan::Lookup::legal &&
          plan.compensationFor(1, 5, lane1Frames) == LA::Plan::Lookup::legal &&
          lane0Frames == 37 && lane1Frames == 13, "planned delays");
    const auto replacement = graph(23, 13);
    unsigned newLane0Frames = 0;
    check(replacement.ok() &&
          replacement.compensationFor(1, 4, newLane0Frames) ==
              LA::Plan::Lookup::legal &&
          newLane0Frames == 23, "replacement graph delay");

    // Capture/render the same variable block size each tick so the Mixer
    // clock remains exact while block boundaries vary. Two 480-frame blocks
    // prime the existing two-period source lookahead.
    std::vector<unsigned> schedule{480, 480};
    const unsigned pattern[] = {37, 211, 1, 127, 360, 480, 19, 61, 223, 480,
                                240, 113, 7, 480};
    unsigned total = 960, nextPattern = 0;
    while (total < 9000) {
        const unsigned size = pattern[nextPattern++ % (sizeof(pattern) / sizeof(pattern[0]))];
        schedule.push_back(size);
        total += size;
    }
    unsigned changeFrame = 0;
    for (unsigned base = 0, index = 0; index < schedule.size(); ++index) {
        const unsigned next = base + schedule[index];
        if (changeFrame == 0 && next >= 4800) {
            changeFrame = next;
            break;
        }
        base = next;
    }
    check(changeFrame > 4000 && changeFrame + 2000 < total, "schedule boundary");

    struct Event { unsigned input; unsigned frame; Frame value; };
    constexpr unsigned inputPulse0 = 4 * period + 17; // Lane 0 and peer lane 1.
    constexpr unsigned guestPulse = 5 * period + 73;  // Guest return output 2.
    const unsigned peerPending = changeFrame - 1 - 2 * period; // In ring at apply.
    const unsigned guestPending = changeFrame - 1;             // Queued at apply.
    const unsigned freshPulse = changeFrame + period;          // After lane change.
    const std::array<Event, 4> events{{
        {0, inputPulse0, {0.25f, -0.125f}},
        {3, guestPulse, {0.5f, 0.25f}},
        {0, peerPending, {0.75f, -0.5f}},
        {3, guestPending, {-0.5f, 0.75f}},
    }};
    const auto expected = [&](unsigned output, unsigned pos) -> Frame {
        constexpr unsigned lookahead = 2 * period;
        if (output == 0) {
            if (pos == inputPulse0 + lookahead + lane0Frames)
                return {0.25f, -0.125f};
            if (pos == freshPulse + lookahead + newLane0Frames)
                return {-0.25f, 0.5f};
            return {};
        }
        if (output == 1) {
            if (pos == inputPulse0 + lookahead + lane1Frames)
                return {0.25f, -0.125f};
            if (pos == peerPending + lookahead + lane1Frames)
                return {0.75f, -0.5f};
            if (pos == freshPulse + lookahead + lane1Frames)
                return {-0.25f, 0.5f};
            return {};
        }
        if (output == 2) {
            if (pos == guestPulse + lookahead)
                return {0.5f, 0.25f};
            if (pos == guestPending + lookahead)
                return {-0.5f, 0.75f};
        }
        return {};
    };

    auto mixer = std::make_unique<Mixer>();
    auto lane0Bank = std::make_unique<SyncBank>();
    auto lane1Bank = std::make_unique<SyncBank>();
    Matrix m;
    m.inputs = 5;
    m.outputs = 4;
    m.sends[0][0] = m.sends[0][1] = {1, 1};
    m.sends[3][2] = {1, 1};
    m.alignment[0] = {lane0Frames, lane0Bank.get()};
    m.alignment[1] = {lane1Frames, lane1Bank.get()};
    mixer->apply(m);

    unsigned base = 0;
    for (const unsigned size : schedule) {
        std::vector<Frame> in0(size), in3(size);
        for (const auto& event : events) {
            if (event.frame < base || event.frame >= base + size) continue;
            (event.input == 0 ? in0 : in3)[event.frame - base] = event.value;
        }
        if (freshPulse >= base && freshPulse < base + size)
            in0[freshPulse - base] = {-0.25f, 0.5f};
        mixer->capture(0, in0);
        mixer->capture(3, in3);
        std::array<std::vector<Frame>, 3> outputs{
            std::vector<Frame>(size), std::vector<Frame>(size), std::vector<Frame>(size)};
        for (unsigned output = 0; output < 3; ++output)
            mixer->render(output, outputs[output]);
        for (unsigned k = 0; k < size; ++k) {
            const unsigned pos = base + k;
            for (unsigned output = 0; output < 3; ++output) {
                const auto want = expected(output, pos);
                check(outputs[output][k].l == want.l && outputs[output][k].r == want.r,
                      "planned alignment pulse frame");
            }
        }
        base += size;
        if (base == changeFrame) {
            // Change only lane 0's approved graph alignment; keep peer and
            // guest-return outputs and every send unchanged.
            m.alignment[0] = {newLane0Frames, lane0Bank.get()};
            mixer->apply(m);
        }
    }
    check(base == total && base > freshPulse + 2 * period + newLane0Frames,
          "planned alignment coverage");
    check(!mixer->readMeters().resyncs, "planned alignment resync");
}

// Approved-plan native projection is bound to the explicit receipt and
// output/edge mapping. A stale, foreign, illegal, missing-storage or
// too-large native delay projection leaves the current native Matrix
// alignment untouched; the native Mixer remains authoritative and keeps
// its existing delay configuration until a matching approved plan arrives.
void approvedNativeProjectionValidation() {
    using LA = LatencyAlignment;
    using InputId = listener_provenance::InputId;
    using Config = listener_provenance::ListenerConfig;
    using Binding = ListenerDelaySession::EdgeSourceBinding;
    using Scope = synthetic_rnd::SyntheticListenerLaneScope;
    const auto nd = [](unsigned id, LA::NodeClass kind, unsigned proc = 0) {
        return LA::Node{id, kind, LA::Clock{48000, 1}, proc, 0, false};
    };
    const auto plan = [&](unsigned proc) {
        return LA::compute(
            {nd(1, LA::NodeClass::passthrough),
             nd(2, LA::NodeClass::processing, proc),
             nd(3, LA::NodeClass::passthrough)},
            {{1, 3}, {2, 3}});
    };
    const auto bind = [](InputId source = InputId::HostMic) {
        return std::vector<Binding>{{1, 3, source}, {2, 3, source}};
    };
    Matrix probe;
    probe.inputs = 5;
    probe.outputs = 4;
    probe.sends[0][0] = probe.sends[0][1] = {1, 1};
    ObservedListenerDelaySession session;
    Scope l1(1, session, 0), l2(2, session, 1);
    check(l1.beginClock() && l2.beginClock(), "projection scope clocks");
    check(l1.configureApproved(1, probe, plan(37), bind()),
          "projection lane 0 plan");
    check(l2.configureApproved(1, probe, plan(13), bind()),
          "projection lane 1 plan");
    const auto r1 = l1.planReceipt();
    const auto r2 = l2.planReceipt();
    check(r1.valid() && r2.valid(), "projection receipts");

    auto bank0 = std::make_unique<SyncBank>();
    auto bank1 = std::make_unique<SyncBank>();
    Matrix native = probe;
    native.alignment[0] = {5, bank0.get(), false};
    const auto before = native;
    check(l1.projectNativeAlignment(native, r1, 0, 1, 3, bank0.get()),
          "native projection installs lane 0");
    check(native.alignment[0].frames == 37 &&
          native.alignment[0].storage == bank0.get() &&
          native.alignment[0].reset &&
          native.alignment[1].frames == before.alignment[1].frames &&
          native.alignment[1].storage == before.alignment[1].storage &&
          !native.alignment[1].reset,
          "native projection updates only target output");
    check(l1.projectNativeAlignment(native, r1, 0, 2, 3, bank0.get()),
          "native zero-edge projection");
    check(native.alignment[0].frames == 0 &&
          native.alignment[0].storage == nullptr &&
          native.alignment[0].reset,
          "native zero-edge projection transparent");

    // Stale/foreign/tampered receipt and invalid target leave the Matrix
    // untouched, including a previously installed valid native delay.
    check(!l1.projectNativeAlignment(native, r2, 0, 1, 3, bank0.get()),
          "cross-lane receipt refused");
    check(native.alignment[0].frames == 0 &&
          native.alignment[0].storage == nullptr,
          "cross-lane projection untouched");
    auto tampered = r1;
    tampered.planOwner = r2.planOwner;
    check(!l1.projectNativeAlignment(native, tampered, 0, 1, 3, bank0.get()),
          "tampered projection receipt refused");
    check(!l1.projectNativeAlignment(native, r1, maxOutputs, 1, 3, bank0.get()),
          "out-of-range output refused");
    Matrix inactive = probe;
    inactive.outputs = 1;
    inactive.alignment[0] = {5, bank0.get(), false};
    const auto inactiveBefore = inactive;
    check(!l1.projectNativeAlignment(inactive, r1, 1, 1, 3, bank0.get()),
          "inactive matrix output refused");
    check(inactive.alignment[0].frames == inactiveBefore.alignment[0].frames &&
          inactive.alignment[0].storage == inactiveBefore.alignment[0].storage &&
          inactive.alignment[1].frames == inactiveBefore.alignment[1].frames &&
          inactive.alignment[1].storage == inactiveBefore.alignment[1].storage &&
          !inactive.alignment[1].reset,
          "inactive output refusal left matrix untouched");
    check(!l1.projectNativeAlignment(native, r1, 0, 3, 5, bank0.get()),
          "illegal edge refused");
    check(!l1.projectNativeAlignment(native, r1, 0, 1, 3, nullptr),
          "missing storage refused");
    check(native.alignment[0].frames == 0 &&
          native.alignment[0].storage == nullptr,
          "rejected projection left native untouched");

    // A plan whose compensation exceeds the native 250 ms/12000-frame bound
    // is approved by the R&D lane but cannot be projected into Mixer; the
    // previous valid native delay and history stay configured.
    auto longBank = std::make_unique<SyncBank>();
    const auto longPlan = plan(48000);
    const auto longBindings = bind();
    const auto longEstimate = session.estimateConfigure(
        0, 9, probe, Config{1, true, true}, longPlan, longBindings);
    check(longPlan.ok() && longEstimate.ok(), "long plan fits R&D budget");
    check(l1.configureApproved(9, probe, longPlan, longBindings),
          "long plan approved");
    const auto longReceipt = l1.planReceipt();
    native.alignment[0] = {37, longBank.get(), false};
    const auto nativeBeforeLong = native;
    unsigned frames = 0;
    check(l1.compensation(longReceipt, 1, 3, frames) && frames == 48000,
          "long plan compensation readable");
    check(!l1.projectNativeAlignment(native, longReceipt, 0, 1, 3, longBank.get()),
          "long native projection rejected");
    check(native.alignment[0].frames == nativeBeforeLong.alignment[0].frames &&
          native.alignment[0].storage == longBank.get() &&
          !native.alignment[0].reset,
          "long rejection kept native delay");
}

void outputAlignment() {
    // Both outputs receive the same impulses. Exercise sub-block, nonintegral
    // block and maximum delays, with no displacement of the other endpoint.
    for (const unsigned ms : {0u,1u,17u,maxSyncMs}) {
        auto mixer = std::make_unique<Mixer>();
        auto storage = std::make_unique<SyncBank>();
        Matrix m;
        m.inputs=1; m.outputs=2;
        m.sends[0][0]=m.sends[0][1]={1,1};
        const unsigned offset=ms*(rate/1000);
        m.alignment[0]={offset,storage.get()};
        mixer->apply(m);
        Block input{},left{},right{};
        unsigned hits=0;
        for (unsigned n=0; n<36; ++n) {
            input.fill({});
            if (n==5) input[211]={.25f,-.125f};
            mixer->capture(0,input);
            mixer->render(0,left);
            mixer->render(1,right);
            for (unsigned k=0; k<period; ++k) {
                const unsigned pos=n*period+k;
                const unsigned expected=7*period+211;
                const bool live=pos==expected+offset;
                check(left[k].l==(live?.25f:0.f) && left[k].r==(live?-.125f:0.f),"wrong sync offset");
                check(right[k].l==(pos==expected?.25f:0.f),"unselected output moved");
                hits+=live;
            }
        }
        check(hits==1 && !mixer->readMeters().resyncs,"sync clock reset");
    }
    auto mixer=std::make_unique<Mixer>();
    auto storage=std::make_unique<SyncBank>();
    Matrix m;
    m.inputs=m.outputs=2;
    m.sends[0][0]={1,0};
    m.sends[1][0]=m.sends[1][1]={0,1};
    m.alignment[0]={period*3+1,storage.get()};
    mixer->apply(m);
    Block mic{},music{},bus{},other{};
    mic.fill({.25f,0});
    music.fill({0,.125f});
    const auto tick=[&] {
        mixer->capture(0,mic);
        mixer->capture(1,music);
        mixer->render(0,bus);
        mixer->render(1,other);
    };
    for (int n=0;n<10;++n) tick();
    check(bus.front().l==.25f,"delayed microphone missing");
    auto muted=m;
    muted.sends[0][0]={};
    mixer->apply(muted);
    const auto onlyMusic=[&] {
        tick();
        for (unsigned k=0;k<period;++k) {
            check(bus[k].l==0 && bus[k].r==.125f,"muted mic leaked or music interrupted");
            check(other[k].r==.125f,"unrelated endpoint interrupted");
        }
    };
    onlyMusic();
    mic.fill({});
    mixer->apply(m);
    for (int n=0;n<9;++n) onlyMusic();
    mic.fill({.25f,0});
    for (int n=0;n<9;++n) tick();
    auto combined=m;
    combined.replace(muted);
    combined.replace(m);
    mixer->apply(combined);
    mic.fill({});
    for (int n=0;n<9;++n) onlyMusic();
    mic.fill({.25f,0});
    for (int n=0;n<9;++n) tick();
    mixer->discontinuity(0);
    mic.fill({});
    for (int n=0;n<9;++n) onlyMusic();
    // Compare every changing sample with the independently rendered bus.
    // No duplicated packet, silent gap or phase jump at the mic mute.
    std::vector<float> reference;
    mic.fill({.25f,0});
    for (unsigned n=0;n<19;++n) {
        if (n==9) mixer->apply(muted);
        if (n==11) { mic.fill({}); mixer->apply(m); }
        for (unsigned k=0;k<period;++k)
            music[k].r=static_cast<float>(1+(n*period+k)%251)/1024;
        tick();
        for (unsigned k=0;k<period;++k) {
            const auto pos=n*period+k;
            if (pos>=2*period) check(other[k].r==static_cast<float>(1+(pos-2*period)%251)/1024,
                                     "reference music changed");
            reference.push_back(other[k].r);
            if (pos>=m.alignment[0].frames)
                check(bus[k].r==reference[pos-m.alignment[0].frames],"music shifted on microphone mute");
            if (n>=9) check(bus[k].l==0,"speech from before mute replayed");
        }
    }
    music.fill({0,.125f});
    for (int n=0;n<6;++n) tick();
    auto off=m;
    off.alignment[0]={};
    mixer->apply(off);
    onlyMusic();
    auto bounced=m;
    bounced.replace(off);
    bounced.replace(m);
    mixer->apply(bounced);
    tick();
    check(bus.back().r==0 && other.back().r==.125f,"coalesced sync reset replayed history");
    auto busMute=m;
    busMute.sends[0][0]=busMute.sends[1][0]={};
    mixer->apply(busMute);
    music.fill({});
    mixer->apply(m);
    for (int n=0;n<9;++n) {
        tick();
        for (auto s : bus) check(!s.l && !s.r,"old bus replayed");
    }
}

// A different microphone must not inherit a queued syllable. A new output
// must not hear history already played by the previous endpoint. Exercise
// both the send and bus delay lines in addition to the maximum alignment.
void replacementHistory() {
    for (bool output : {false,true}) for (bool busFx : {false,true}) {
        auto mixer=std::make_unique<Mixer>();
        auto storage=std::make_unique<SyncBank>();
        Matrix mix;
        mix.inputs=mix.outputs=2;
        mix.sends[0][0]={1,0};
        mix.sends[1][0]=mix.sends[1][1]={0,1};
        mix.alignment[0]={maxSyncFrames,storage.get()};
        fx::Draft delay;
        check(delay.append(L"delay",0,0,std::array{23.,50.,40.}) &&
              mix.effects.attach(0,0,delay) &&
              (!busFx || mix.effects.attach(fx::bus,0,delay)), "replacement delay setup");
        mixer->apply(mix);
        Block voice{},music{},mixOut{},headphones{};
        constexpr unsigned swap=48, restart=swap+36;
        const auto signal=[](unsigned pos){ return float(1+pos%251)/1024; };
        for (unsigned n=0;n<restart+36;++n) {
            if (n==swap) mixer->replacePort(0,output);
            voice.fill({n<swap ? .25f : n<restart ? 0.f : -.25f,0});
            for (unsigned k=0;k<period;++k) music[k].r=signal(n*period+k);
            mixer->capture(0,voice);
            mixer->capture(1,music);
            mixer->render(0,mixOut);
            mixer->render(1,headphones);
            if (n+1==swap) check(mixOut.back().l>0,"missing pre-swap signal");
            if (n<swap) continue;
            for (unsigned k=0;k<period;++k) {
                const unsigned pos=n*period+k, after=pos-swap*period;
                constexpr unsigned latency=Timeline::target+maxSyncFrames;
                check(headphones[k].r==signal(pos-Timeline::target),"independent output interrupted");
                if (pos<restart*period+latency)
                    check(mixOut[k].l==0,"old input, alignment or effect history replayed");
                if (output && after<latency)
                    check(mixOut[k].r==0,"old output queue replayed");
                if (!busFx && (!output || after>=latency+period))
                    check(mixOut[k].r==signal(pos-latency),"another send lost alignment");
            }
        }
        check(mixOut.back().l<0 && !mixer->readMeters().resyncs,"replacement did not recover cleanly");
    }
}


void channelModes() {
    static_assert(maxInputs == 8 && maxOutputs == 8);
    Channel input;
    input.configure({false, false, false, true, false});
    auto value = input.process({0.6f, -0.2f});
    check(near(value.l, 0.2f) && near(value.r, 0.2f), "input stereo average");
    input.configure({false, false, false, false, true});
    value = input.process({0.6f, -0.2f});
    check(near(value.l, -0.6f) && near(value.r, 0.2f), "polarity invert preserves stereo");

    auto mixer = std::make_unique<Mixer>();
    Matrix mix;
    mix.inputs = maxInputs;
    mix.outputs = maxOutputs;
    mix.sends[7][6] = mix.sends[7][7] = {1, 0.5f};
    mix.modes[6] = BusMode::mono;
    mix.modes[7] = BusMode::swap;
    mixer->apply(mix);
    Block source, mono, swapped;
    source.fill({0.6f, -0.2f});
    auto tick = [&] {
        mixer->capture(7, source);
        mixer->render(6, mono);
        mixer->render(7, swapped);
    };
    for (int i = 0; i < 4; ++i) tick();
    check(near(mono.back().l, 0.25f) && near(mono.back().r, 0.25f), "bus fold after pan");
    check(near(swapped.back().l, -0.1f) && near(swapped.back().r, 0.6f), "swap on eighth bus");
    const auto levels = mixer->readMeters();
    check(near(levels.outputs[7].l, 0.1f) && near(levels.outputs[7].r, 0.6f), "bus meters after swap");
    auto next = mix;
    next.modes = {};
    next.processing[7] = {false, false, false, true, true};
    mix.replace(next);
    mixer->apply(mix);
    for (int i = 0; i < 4; ++i) tick();
    check(near(swapped.back().l, -0.2f) && near(swapped.back().r, -0.1f), "mode reset on live edit");
}

void channelRemapResetsDynamics() {
    Channel compressor;
    Processing active{false, false, true};
    compressor.configure(active);
    const Frame loud{0.8f, 0.8f};
    for (int i = 0; i < 4000; ++i) compressor.process(loud);
    const Frame reduced = compressor.process(loud);
    check(reduced.l < 0.4f, "compressor gain engages before remap");

    // Changing the channel remap clears the detector; the old reduction
    // envelope must not suppress the remapped quiet signal.
    for (bool mono : {false, true}) {
        Channel strip;
        strip.configure(active);
        for (int i = 0; i < 4000; ++i) strip.process(loud);
        Processing remapped = active;
        if (mono) remapped.mono = true;
        else remapped.invert = true;
        strip.configure(remapped);
        const Frame quiet{0.05f, 0};
        const float expected = mono ? 0.025f : 0.05f;
        check(near(std::abs(strip.process(quiet).l), expected),
              "channel remap clears stale compressor gain");
    }
}

void gateSettings() {
    Channel input;
    Processing controls{false, true, false};
    controls.shape = Gate::fromSettings(-20, 0, 1, 0, -20);
    input.configure(controls);
    const Frame quiet{0.01f, -0.02f}, loud{0.2f, -0.02f};
    check(near(input.process(quiet).l, 0.001f), "gate closed attenuation");
    check(near(input.process(loud).r, -0.02f), "zero attack opens both channels");
    for (unsigned i = 0; i < rate / 1000; ++i) {
        // Fader updates must not reset an unchanged gate.
        input.configure(controls);
        check(near(input.process(quiet).r, -0.02f), "gate hold time");
    }
    check(near(input.process(quiet).r, -0.002f), "zero release after hold");
    controls.shape = Gate::fromSettings(-20, 10, 0, 10, -20);
    input.configure(controls);
    Frame value;
    for (unsigned i = 0; i < period; ++i) value = input.process(loud);
    const float opened = 1 - 0.9f * std::exp(-1.0f);
    check(near(value.l, loud.l * opened), "gate attack time constant");
    for (unsigned i = 0; i < period; ++i) value = input.process(quiet);
    const float closing = 0.1f + (opened - 0.1f) * std::exp(-1.0f);
    check(near(value.r, quiet.r * closing), "gate release with no hold");
    controls.gate = false;
    input.configure(controls);
    check(near(input.process(quiet).r, quiet.r), "gate bypass");
}

void gateShapeContinuity() {
    Channel gate;
    Processing controls{false, true, false};
    controls.shape = Gate::fromSettings(-20, 0, 1000, 100, -20);
    gate.configure(controls);
    const Frame loud{0.2f, -0.02f}, quiet{0.01f, -0.02f};
    Frame value = gate.process(loud);
    check(near(value.l, loud.l), "gate opens before hold edit");
    for (unsigned i = 0; i < 100; ++i) value = gate.process(quiet);
    check(near(value.r, quiet.r), "gate holds before lowering hold");

    // Shortening hold clamps the retained countdown. Release still starts
    // from the current envelope instead of jumping to the damping floor.
    controls.shape = Gate::fromSettings(-20, 0, 0, 100, -20);
    gate.configure(controls);
    const double release = -std::expm1(-1000.0 / (rate * 100.0));
    const float expected = static_cast<float>(1 + (controls.shape.damping - 1) * release);
    value = gate.process(quiet);
    check(near(value.r, quiet.r * expected), "shortened hold clamps and keeps release smoothing");
    check(std::abs(value.r) < std::abs(quiet.r), "shortened hold stops reopening");
    for (unsigned i = 0; i < rate; ++i) value = gate.process(quiet);
    check(near(value.r, quiet.r * controls.shape.damping), "gate settles at damping after shortened hold");

    Channel normal;
    Processing hold{false, true, false};
    hold.shape = Gate::fromSettings(-20, 0, 1, 0, -20);
    normal.configure(hold);
    normal.process(loud);
    for (unsigned i = 0; i < rate / 1000; ++i) {
        normal.configure(hold);
        check(near(normal.process(quiet).r, quiet.r), "unchanged hold keeps its normal duration");
    }
    check(near(normal.process(quiet).r, quiet.r * hold.shape.damping), "unchanged hold still releases");
}

void gateRestartRecovery() {
    // Re-enabling the gate without audio in between must not reuse the old
    // detector envelope and pop open on quiet input.
    Channel restarted;
    Processing controls{false, true, false};
    controls.shape = Gate::fromSettings(-20, 0, 0, 100, -20);
    controls.shape.usePeak = false;
    restarted.configure(controls);
    const Frame loud{0.5f, 0}, quiet{0.001f, 0};
    for (unsigned i = 0; i < 200; ++i) restarted.process(loud);
    Processing off = controls;
    off.gate = false;
    restarted.configure(off);
    restarted.configure(controls);
    Frame value = restarted.process(quiet);
    check(near(value.l, quiet.l * controls.shape.damping),
          "gate restart discards pre-bypass detector history");

    // A closed peak-mode gate switching to the smoothed detector must not
    // reopen from old loud history that was not driving the gate.
    Channel shaped;
    controls.gate = true;
    controls.shape = Gate::fromSettings(-20, 0, 0, 0, -20);
    controls.shape.usePeak = true;
    shaped.configure(controls);
    for (unsigned i = 0; i < 200; ++i) shaped.process(loud);
    value = shaped.process(quiet);
    check(near(value.l, quiet.l * controls.shape.damping), "peak gate closes on quiet input");
    controls.shape.usePeak = false;
    shaped.configure(controls);
    value = shaped.process(quiet);
    check(near(value.l, quiet.l * controls.shape.damping),
          "switching to detector does not reopen from stale history");

    // Keeping a compressor active preserves its running detector across a
    // gate bypass, but the next gate run still starts from fresh state and
    // must not open on a quiet sample from pre-bypass detector history.
    Channel combined;
    controls = Processing{false, true, true};
    controls.shape = Gate::fromSettings(-60, 0, 0, 0, -20);
    controls.shape.usePeak = false;
    combined.configure(controls);
    const Frame loudGate{0.05f, 0}, veryQuiet{0.0005f, 0};
    for (unsigned i = 0; i < 200; ++i) combined.process(loudGate);
    Processing noGate = controls;
    noGate.gate = false;
    combined.configure(noGate);
    combined.configure(controls);
    value = combined.process(veryQuiet);
    check(std::abs(value.l - veryQuiet.l * controls.shape.damping) < 1e-6f,
          "gate restart with compressor does not open on quiet input");

    // A threshold edit during hold keeps the running envelope and countdown
    // instead of resetting to damping.
    Channel threshold;
    controls.shape = Gate::fromSettings(-20, 0, 100, 0, -20);
    controls.shape.usePeak = true;
    threshold.configure(controls);
    threshold.process(loud);
    value = threshold.process(quiet);
    check(near(value.l, quiet.l), "threshold fixture holds quiet input");
    Processing raised = controls;
    raised.shape.threshold = Gate::fromSettings(-10, 0, 100, 0, -20).threshold;
    threshold.configure(raised);
    value = threshold.process(quiet);
    check(near(value.l, quiet.l), "threshold edit keeps the running hold");
}

void protection() {
    auto mixer = std::make_unique<Mixer>();
    Matrix matrix;
    matrix.inputs = maxInputs;
    matrix.outputs = maxOutputs;
    for (auto& input : matrix.sends) input.fill({63.1f, 63.1f});
    mixer->apply(matrix);
    Block source, result;
    source.fill({1, -0.5f});
    for (int n = 0; n < 8; ++n) {
        for (unsigned i = 0; i < maxInputs; ++i) mixer->capture(i, source);
        for (unsigned i = 0; i < maxOutputs; ++i) {
            mixer->render(i, result);
            for (auto s : result) {
                check(std::abs(s.l) <= 0.89126f && near(s.r, -0.5f * s.l), "linked limiter");
            }
        }
    }
    const auto meters = mixer->readMeters();
    for (unsigned i = 0; i < maxOutputs; ++i) check(meters.limited[i], "overload meter");

    Channel strip;
    auto sanitized = strip.process({std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()});
    check(sanitized.l == 0 && sanitized.r == 0, "malformed samples");
    strip.configure({true, false, false});
    for (unsigned i = 0; i < rate; ++i) strip.process({0.4f, 0.4f});
    check(near(strip.process({0.4f, 0.4f}).l, 0), "DC rejection");
    strip.configure({false, true, false});
    for (unsigned i = 0; i < rate; ++i) strip.process({0.001f, 0.001f});
    check(strip.process({0.001f, 0.001f}).l == 0, "noise gate");
    for (unsigned i = 0; i < period * 4; ++i) strip.process({0.3f, 0.3f});
    check(near(strip.process({0.3f, 0.3f}).l, 0.3f), "gate opens");
    strip.configure({false, false, true});
    for (unsigned i = 0; i < rate; ++i) strip.process({1, 0.5f});
    const auto compressed = strip.process({1, 0.5f});
    check(compressed.l > 0.24f && compressed.l < 0.26f && near(compressed.l, 2 * compressed.r), "compression");
}

void midBlockPeak() {
    auto mixer = std::make_unique<Mixer>();
    Matrix matrix;
    matrix.inputs = matrix.outputs = 1;
    matrix.sends[0][0] = {1, 1};
    mixer->apply(matrix);
    Block input{}, output;
    input.fill({0.25f, -0.125f});
    for (int i = 0; i < 4; ++i) {
        mixer->capture(0,input);
        mixer->render(0,output);
    }
    input[50] = {0.75f,0};
    input[201] = {0.5f,-2};
    mixer->capture(0,input);
    // Consume the two preceding blocks and discard their meter readings.
    for (int i = 0; i < 2; ++i) {
        mixer->render(0,output);
        mixer->capture(0,input);
    }
    mixer->readMeters();
    mixer->render(0,output);
    const auto meter = mixer->readMeters();
    for (unsigned n = 0; n < 201; ++n)
        check(output[n].l == input[n].l && output[n].r == input[n].r, "clean limiter prefix");
    check(near(output[201].r,-0.89125094f) && near(output[201].l,0.89125094f / 4),
          "first transient limits both channels");
    check(output.back().l < 0.25f && output.back().l > output[202].l, "release within packet");
    check(meter.limited[0] && meter.outputs[0].l == 0.75f && near(meter.outputs[0].r,0.89125094f),
          "peak meter spans prefix and limited suffix");
}

void captureDiagnostics() {
    Matrix mix;
    mix.inputs=mix.outputs=1;
    mix.processing[0].mono=true;
    auto mixer=std::make_unique<Mixer>();
    mixer->apply(mix);
    Block input{};
    input.fill({0.5f,-0.5f});
    mixer->inspect(17);
    mixer->capture(0,input);
    auto a=mixer->readMeters();
    check(a.capture.packet && a.capture.raw.l==0.5f && !a.capture.preGate.l &&
          !a.capture.processed.r && !a.inputs[0].l,"mono before gate");
    mixer->inspect(33);
    check(!mixer->readMeters().capture.packet,"missing input labelled silent");
    mix.processing[0].gate=true;
    mixer->apply(mix);
    mixer->inspect(49);
    input.fill({0.002f,0.002f});
    mixer->capture(0,input);
    a=mixer->readMeters();
    check(a.capture.preGate.r>0 && !a.capture.processed.l && !a.inputs[0].r,"gate stage");
    mixer->inspect(0);
    mixer->capture(0,input);
    check(!mixer->readMeters().capture.packet,"disabled diagnostics");
}

void passthroughCapture() {
    auto mixer = std::make_unique<Mixer>();
    Matrix mix;
    mix.inputs = mix.outputs = 1;
    mix.sends[0][0] = {0.0625f, 0.03125f};
    mixer->apply(mix);
    Block input{}, out{};
    input[0] = {std::numeric_limits<float>::quiet_NaN(), -std::numeric_limits<float>::infinity()};
    input[1] = {9, -10};
    input.back() = {0.5f, -0.5f};
    for (int n = 0; n < 5; ++n) {
        mixer->capture(0,input);
        mixer->render(0,out);
    }
    const auto peak = mixer->readMeters().inputs[0];
    check(peak.l == 8 && peak.r == 8, "plain input meters see sanitized samples");
    check(out[0].l == 0 && out[0].r == 0 && out[1].l == 0.5f && out[1].r == -0.25f,
          "plain input rejects nonfinite values and clamps before gain");
    check(out.back().l == 0.03125f && out.back().r == -0.015625f, "stereo gain order");

    Channel channel;
    channel.configure({false,true,false});
    channel.process({1,1});
    channel.configure({});
    check(!channel.passthrough(), "previous detector must be cleared first");
    channel.process({});
    check(channel.passthrough(), "passthrough after detector reset");
}

void peakParity() {
    // A diagnostic forces the scalar capture path. Swapping the bus uses
    // the full linked limiter for every frame, including below threshold.
    const auto same=[](Frame a, Frame b) { return std::memcmp(&a,&b,sizeof(Frame))==0; };
    constexpr auto inf=std::numeric_limits<float>::infinity();
    constexpr auto nan=std::numeric_limits<float>::quiet_NaN();
    constexpr auto tiny=std::numeric_limits<float>::denorm_min();
    constexpr unsigned sizes[]={1,2,3,17,127,240,479,480,481,511,960,1537,2048};
    unsigned compared=0;
    for (unsigned size:sizes) {
        auto quick=std::make_unique<Mixer>(), full=std::make_unique<Mixer>();
        Matrix mix;
        mix.inputs=mix.outputs=1;
        mix.sends[0][0]={1,1};
        quick->apply(mix);
        mix.modes[0]=BusMode::swap;
        full->apply(mix);
        full->inspect(1);
        std::vector<Frame> in(size), a(size), b(size);
        const auto warmup=2+(Timeline::target+size-1)/size;
        const auto wrap=warmup+Timeline::capacity/size+3;
        for (unsigned block=0;block<wrap+warmup+12;++block) {
            for (unsigned k=0;k<size;++k) {
                const auto n=block*size+k;
                in[k]={float(n%173)/256,-float(n%193)/256};
            }
            if (block==warmup) in[0]={-0.f,tiny};
            if (block==warmup+1) in.back()={0.89125094f,-0.89125094f};
            if (block==wrap) in[size/2]={0.5f,-std::nextafter(0.89125094f,1.f)};
            if (block==wrap+1) in.back()={nan,-inf};
            if (block==wrap+2) in[size/2]={inf,nan};
            if (block==wrap+3) in[0]={-8.5f,9.f};
            if (block==wrap+4) in.back()={8.f,-8.f};
            quick->capture(0,in);
            full->capture(0,in);
            quick->render(0,a);
            full->render(0,b);
            for (unsigned k=0;k<size;++k)
                check(same(a[k],{b[k].r,b[k].l}),"plain and scalar output differ");
            compared+=size;
            if (block%3==2) {
                const auto x=quick->readMeters(), y=full->readMeters();
                check(same(x.inputs[0],y.inputs[0]) && same(x.outputs[0],{y.outputs[0].r,y.outputs[0].l}) &&
                      x.limited==y.limited && x.resyncs==y.resyncs,"plain and scalar peak or flag differs");
            }
        }
        std::vector<Frame> backlog(2*Timeline::capacity+7,Frame{0.25f,-0.125f});
        backlog[17]={9.f,-7.f};
        for (auto* current:{quick.get(),full.get()}) {
            current->readMeters();
            current->capture(0,backlog);
            const auto input=current->readMeters().inputs[0];
            check(input.l==8.f && input.r==7.f,"overwritten peak lost across multiple wraps");
        }
    }
    std::cout<<compared<<" stereo frames matched scalar capture and limiter.\n";
}

void steadyReads() {
    Timeline line;
    constexpr unsigned start = Timeline::capacity - 23;
    const auto value = [](unsigned i) {
        return Frame{(i % 17) * 0.03125f, (i % 11) * -0.0625f};
    };
    for (unsigned n = 0; n < start + period + Timeline::target; ++n) line.put(value(n));
    // Both clocks run at 1:1. Only the first cursor is directly sample-aligned.
    for (double fraction : {0.0, 0.25}) {
        Timeline::Cursor cursor{start + fraction, true};
        unsigned resyncs = 0;
        Block out;
        out.fill({0.25f, -0.125f});
        Frame gain{0.5f, 0.75f};
        line.read(cursor, out, gain, gain, resyncs);
        for (unsigned k = 0; k < period; ++k) {
            const auto a = value(start + k), b = value(start + k + 1);
            const float t = static_cast<float>(fraction);
            check(out[k].l == 0.25f + 0.5f * (a.l + t * (b.l - a.l)) &&
                  out[k].r == -0.125f + 0.75f * (a.r + t * (b.r - a.r)), "ring wrap and interpolation");
        }
        check(cursor.at == start + period + fraction && !resyncs, "steady clock position");
    }
    // Offset and odd length inside a larger buffer. Check both guard frames.
    Timeline::Cursor cursor{start + 8, true};
    Frame gain{0.5f, 0.75f};
    unsigned resyncs = 0;
    Block dest{};
    dest.fill({0.5f, 0.25f});
    auto span = std::span(dest).subspan(1, period - 9);
    line.read(cursor, span, gain, gain, resyncs);
    for (unsigned i = 0; i < dest.size(); ++i) {
        Frame expected{0.5f, 0.25f};
        if (i > 0 && i <= span.size()) expected.add(value(start + 7 + i),gain);
        check(dest[i].l == expected.l && dest[i].r == expected.r, "odd wrapped span and guards");
    }
    check(!resyncs && cursor.at == start + period - 1, "odd span cursor");
}

void silentBus() {
    auto mixer = std::make_unique<Mixer>();
    Matrix mix;
    mix.inputs = mix.outputs = 1;
    mixer->apply(mix);
    Block source, out;
    out.fill({1,1});
    mixer->render(0, out);
    for (auto sample : out) check(sample.l == 0 && sample.r == 0, "empty bus clears old output");
    mix.sends[0][0] = {1,1};
    mixer->apply(mix);
    source.fill({4,4});
    for (int n = 0; n < 4; ++n) {
        mixer->capture(0, source);
        mixer->render(0, out);
    }
    const float limited = out.back().l / 4;
    mix.sends[0][0] = {};
    mixer->apply(mix);
    mixer->render(0, out);
    check(mixer->readMeters().limited[0], "silent bus preserves unreported peak");
    for (int n = 1; n < 10; ++n) mixer->render(0, out);
    check(mixer->readMeters().outputs[0].l == 0, "empty bus resets meters");
    mix.sends[0][0] = {1,1};
    mixer->apply(mix);
    source.fill({0.25f,0.25f});
    for (int n = 0; n < 3; ++n) {
        mixer->capture(0, source);
        mixer->render(0, out);
    }
    // Ten disconnected blocks and three quiet blocks, including pre-roll.
    float recovered = limited;
    for (unsigned k = 0; k < 13 * period; ++k) recovered += (1 - recovered) * 0.000208f;
    check(near(out.back().l, recovered * 0.25f), "limiter release advances while disconnected");
}

// Devices with long periods, one of them resampled so its blocks differ by a frame.
void longPeriods() {
    for (const unsigned size : {1024u, 1115u, 2048u}) {
        const auto line = std::make_unique<Timeline>();
        Timeline::Cursor cursor;
        Frame gain{1, 1};
        unsigned resyncs = 0, position = 0;
        std::vector<Frame> out(size);
        for (unsigned block = 0; block < 200; ++block) {
            const unsigned incoming = size - (size % 2 && block % 2);
            for (unsigned i = 0; i < incoming; ++i) line->put({static_cast<float>(position + i), 0});
            position += incoming;
            std::fill(out.begin(), out.end(), Frame{});
            const unsigned wanted = size - (size % 2 && block % 2);
            line->read(cursor, std::span(out).first(wanted), gain, {1, 1}, resyncs);
            check(cursor.primed == (block > 0), "long period starts after two blocks");
            for (unsigned i = 1; block > 1 && i < wanted; ++i)
                check(out[i].l - out[i - 1].l == 1, "long period keeps its pitch");
        }
        check(resyncs == 0, "long period without resync");
    }
}
void clocks(unsigned blocks) {
    Timeline line;
    Timeline::Cursor fast{}, slow{};
    Frame a{}, b{};
    Block samples;
    unsigned resyncs = 0;
    // Two independent sinks each offset by 200 ppm in opposite directions.
    for (unsigned n = 0; n < blocks; ++n) {
        for (unsigned k = 0; k < period; ++k) line.put({0.1f,-0.1f});
        samples.fill({});
        line.read(fast, samples, a, {1,1}, resyncs);
        if (n % 5000 == 4999) line.read(fast, samples, a, {1,1}, resyncs);
        if (n % 5000 != 4999) line.read(slow, samples, b, {1,1}, resyncs);
    }
    check(resyncs == 0 && slow.primed && fast.primed, "drift within buffer budget");
    check(line.end() == std::uint64_t(blocks) * period, "frame counter overflow");
    std::cout << line.end() << " simulated frames per input. Fast and slow sinks, zero drift resyncs.\n";
    for (unsigned n = 0; n < Timeline::capacity + period; ++n) line.put({0.22f, 0.11f});
    samples.fill({});
    line.read(slow, samples, b, {1,1}, resyncs);
    check(resyncs == 1 && near(samples.back().l, 0.22f), "jump to fresh frames after stall");
    for (int i = 0; i < 6; ++i) line.read(slow, samples, b, {1,1}, resyncs);
    check(!slow.primed && b.l == 0, "no replay on underflow");
}
// Two distinct synthetic sources with independent stateful effects and
// channel diagnostics. Muting, bypassing, resynchronizing or rebinding route
// A must leave route B sample-for-sample bit-identical to an untouched
// reference mixer, including B's compressor diagnostic readings.
void isolatedRouteBitExact() {
    const auto build = [](bool aOpen, bool aEffect) {
        Matrix m;
        m.inputs = m.outputs = 2;
        m.sends[0][0] = aOpen ? Frame{1, 1} : Frame{};
        m.sends[1][1] = {1, 1};
        m.processing[1].compressor = true;
        fx::Draft bSend, bBus;
        const std::array<double, 2> color{0.2, 0.6};
        check(bSend.append(L"voiceColor", 0, 0, color), "valid B send effect");
        check(m.effects.attach(1, 1, bSend), "attach B send effect");
        const std::array<double, 6> busComp{-12, 2, 5, 120, 2, 4};
        check(bBus.append(L"compressor", 0, 0, busComp), "valid B bus compressor");
        check(m.effects.attach(fx::bus, 1, bBus), "attach B bus compressor");
        if (aEffect) {
            fx::Draft a;
            const std::array<double, 6> params{-20, 2, 0, 100, 0, 0};
            check(a.append(L"compressor", 0, 0, params), "valid A send effect");
            check(m.effects.attach(0, 0, a), "attach A send effect");
        }
        return m;
    };
    Matrix initial = build(true, true);
    const unsigned aSlot = initial.effects.rack(0, 0).front().slot;
    const auto bBus = initial.effects.rack(fx::bus, 1);
    check(!bBus.empty(), "B bus compressor exists");
    const unsigned bSlot = bBus.front().slot;
    check(aSlot != bSlot, "independent routes own distinct compressor slots");
    auto mixed = std::make_unique<Mixer>();
    auto reference = std::make_unique<Mixer>();
    mixed->apply(initial);
    reference->apply(initial);
    Matrix control = initial;
    const auto applyNext = [&](const Matrix& next) {
        Matrix pending = control;
        pending.replace(next);
        mixed->apply(pending);
        control = pending;
        control.restart = {};
    };
    const auto same = [](Frame a, Frame b) {
        return std::bit_cast<std::uint32_t>(a.l) == std::bit_cast<std::uint32_t>(b.l) &&
               std::bit_cast<std::uint32_t>(a.r) == std::bit_cast<std::uint32_t>(b.r);
    };
    Block srcA, srcB, outA, outB, refA, refB;
    const auto block = [&](unsigned index) {
        for (unsigned n = 0; n < period; ++n) {
            const auto t = static_cast<double>(index * period + n);
            srcA[n] = {static_cast<float>(std::sin(t * 0.017) * 0.32),
                       static_cast<float>(std::cos(t * 0.031) * 0.22)};
            srcB[n] = {static_cast<float>((static_cast<int>((index * period + n) % 97) - 48) / 320.0),
                       static_cast<float>(std::sin(t * 0.047) * 0.27)};
        }
        // Preserve signed zero and a subnormal in the untouched source.
        srcB[7] = {-0.f, std::numeric_limits<float>::denorm_min()};
        srcB[211] = {std::numeric_limits<float>::denorm_min(), -0.f};
    };
    const auto tick = [&](unsigned index) {
        block(index);
        mixed->capture(0, srcA);
        mixed->capture(1, srcB);
        mixed->render(0, outA);
        mixed->render(1, outB);
        reference->capture(0, srcA);
        reference->capture(1, srcB);
        reference->render(0, refA);
        reference->render(1, refB);
        for (unsigned n = 0; n < period; ++n)
            check(same(outB[n], refB[n]), "independent route B stayed bit-exact");
        const auto m = mixed->readMeters();
        const auto r = reference->readMeters();
        check(m.compressorLive[1] == r.compressorLive[1] &&
              std::bit_cast<std::uint32_t>(m.compressorGain[1]) ==
                  std::bit_cast<std::uint32_t>(r.compressorGain[1]),
              "route B channel compressor diagnostic unchanged");
        check(m.fxCompressor[bSlot].live == r.fxCompressor[bSlot].live &&
              std::bit_cast<std::uint32_t>(m.fxCompressor[bSlot].gain) ==
                  std::bit_cast<std::uint32_t>(r.fxCompressor[bSlot].gain),
              "route B FX compressor diagnostic unchanged");
        return m;
    };
    for (unsigned i = 0; i < 6; ++i) tick(i);
    applyNext(build(false, true));
    tick(6);
    check(outA.back().l == 0 && outA.back().r == 0, "muted route A is silent");
    applyNext(build(true, false));
    tick(7);
    mixed->discontinuity(0);
    auto meter = tick(8);
    check(meter.resyncs > 0, "route A resync actually occurred");
    mixed->replacePort(0, false);
    tick(9);
    mixed->replacePort(0, true);
    tick(10);
    {
        Matrix closed = control;
        closed.sends[0][0] = {};
        auto pending = control;
        pending.replace(closed);
        pending.replace(initial);
        mixed->apply(pending);
        control = pending;
        control.restart = {};
    }
    tick(11);
    for (unsigned i = 12; i < 20; ++i) tick(i);
}

// Two distinct real mixer sources: a native channel gate on input 0 and an
// FX gate -> compressor -> voiceColor rack on input 1. Native gate shape and
// restart edits must leave route 1's hold tail, output and diagnostics
// bit-identical to an untouched reference. VoiceColor neutral edits on route 1
// must leave route 0's running gate tail bit-identical, then resume route 1's
// filter history continuously.
void gateAndVoiceColorRouteIsolation() {
    const auto same = [](Frame a, Frame b) {
        return std::bit_cast<std::uint32_t>(a.l) == std::bit_cast<std::uint32_t>(b.l) &&
               std::bit_cast<std::uint32_t>(a.r) == std::bit_cast<std::uint32_t>(b.r);
    };
    const auto gateProcessing = [](bool on, double threshold, double hold, bool usePeak) {
        Processing p;
        p.gate = on;
        p.shape = Gate::fromSettings(threshold, 0, hold, 20, -20);
        p.shape.usePeak = usePeak;
        return p;
    };
    const auto makePlan = [&](Processing a, bool neutralColor, double bHold) {
        Matrix m;
        m.inputs = m.outputs = 2;
        m.sends[0][0] = {1, 1};
        m.sends[1][1] = {1, 1};
        m.processing[0] = a;
        m.processing[1].compressor = true;
        fx::Draft b;
        const std::array gate{-20., 0., bHold, 5., -60.};
        const std::array comp{-12., 2., 5., 120., 2., 4.};
        const std::array color = neutralColor ? std::array{0., 0.} : std::array{0.25, 0.75};
        check(b.append(L"gate", 0, 0, gate), "valid B FX gate");
        check(b.append(L"compressor", 1, 0, comp), "valid B FX compressor");
        check(b.append(L"voiceColor", 2, 0, color), "valid B voiceColor");
        check(m.effects.attach(1, 1, b), "attach B FX combination");
        return m;
    };
    const auto applyNext = [](Mixer& mixer, Matrix& control, const Matrix& next) {
        Matrix pending = control;
        pending.replace(next);
        mixer.apply(pending);
        control = pending;
        control.restart = {};
    };
    const auto fillA = [](Block& block, unsigned index) {
        const float amp = index < 8 ? 0.4f : 0.02f;
        for (unsigned n = 0; n < period; ++n) {
            const auto t = static_cast<double>(index * period + n);
            block[n] = {static_cast<float>(std::sin(t * 0.017) * amp),
                        static_cast<float>(std::cos(t * 0.031) * amp)};
        }
    };
    const auto fillB = [](Block& block, unsigned index, unsigned loud, float quiet) {
        const float amp = index < loud ? 0.4f : quiet;
        for (unsigned n = 0; n < period; ++n) {
            const auto t = static_cast<double>(index * period + n);
            block[n] = {static_cast<float>(std::sin(t * 0.023) * amp),
                        static_cast<float>(std::cos(t * 0.037) * amp)};
        }
    };

    {
        const Processing initialA = gateProcessing(true, -20, 500, false);
        Matrix initial = makePlan(initialA, false, 100);
        const auto rack = initial.effects.rack(1, 1);
        check(rack.size() == 3 && rack[1].kind == fx::Kind::compressor, "B compressor slot present");
        const unsigned bComp = rack[1].slot;
        auto mixed = std::make_unique<Mixer>();
        auto reference = std::make_unique<Mixer>();
        mixed->apply(initial);
        reference->apply(initial);
        Matrix control = initial;
        Block inA, inB, outA, outB, refA, refB;
        bool tail = false, changed = false;
        for (unsigned i = 0; i < 28; ++i) {
            if (i == 10) applyNext(*mixed, control, makePlan(gateProcessing(true, -20, 0, false), false, 100));
            if (i == 13) applyNext(*mixed, control, makePlan(gateProcessing(true, -10, 0, true), false, 100));
            if (i == 16) applyNext(*mixed, control, makePlan(gateProcessing(false, -10, 0, true), false, 100));
            if (i == 18) applyNext(*mixed, control, makePlan(gateProcessing(true, -20, 0, false), false, 100));
            if (i == 20) {
                applyNext(*mixed, control, makePlan(gateProcessing(false, -20, 0, false), false, 100));
                applyNext(*mixed, control, makePlan(gateProcessing(true, -20, 0, false), false, 100));
            }
            fillA(inA, i);
            fillB(inB, i, 10, 0.05f);
            mixed->capture(0, inA);
            mixed->capture(1, inB);
            mixed->render(0, outA);
            mixed->render(1, outB);
            reference->capture(0, inA);
            reference->capture(1, inB);
            reference->render(0, refA);
            reference->render(1, refB);
            for (unsigned n = 0; n < period; ++n)
                check(same(outB[n], refB[n]), "route B tail stayed bit-exact across native gate edits");
            const auto m = mixed->readMeters();
            const auto r = reference->readMeters();
            check(m.compressorLive[1] == r.compressorLive[1] &&
                  std::bit_cast<std::uint32_t>(m.compressorGain[1]) ==
                      std::bit_cast<std::uint32_t>(r.compressorGain[1]),
                  "route B channel compressor diagnostic unchanged");
            check(m.fxCompressor[bComp].live == r.fxCompressor[bComp].live &&
                  std::bit_cast<std::uint32_t>(m.fxCompressor[bComp].gain) ==
                      std::bit_cast<std::uint32_t>(r.fxCompressor[bComp].gain),
                  "route B FX compressor diagnostic unchanged");
            check(same(m.outputs[1], r.outputs[1]), "route B output peak unchanged");
            if (i >= 12 && i <= 22 && std::abs(outB.back().l) > 0.001f) tail = true;
            for (unsigned n = 0; n < period; ++n)
                if (!same(outA[n], refA[n])) changed = true;
        }
        check(tail, "route B hold tail was observable during A edits");
        check(changed, "native gate edits actually changed route A");
    }

    {
        const Processing initialA = gateProcessing(true, -20, 500, false);
        Matrix initial = makePlan(initialA, false, 200);
        auto mixed = std::make_unique<Mixer>();
        auto refA = std::make_unique<Mixer>();
        auto refB = std::make_unique<Mixer>();
        mixed->apply(initial);
        refA->apply(initial);
        refB->apply(initial);
        Matrix control = initial, controlB = initial;
        Block inA, inB, outA, outB, refOutA, refAOutB, refBOut, refBOutA;
        bool aTail = false, bChanged = false;
        for (unsigned i = 0; i < 32; ++i) {
            const Matrix hold = makePlan(initialA, false, 20);
            const Matrix neutral = makePlan(initialA, true, 20);
            if (i == 10) {
                applyNext(*mixed, control, hold);
                applyNext(*refB, controlB, hold);
            }
            if (i == 13) applyNext(*mixed, control, neutral);
            if (i == 16) applyNext(*mixed, control, hold);
            fillA(inA, i);
            fillB(inB, i, 20, 0.08f);
            for (auto* m : {mixed.get(), refA.get(), refB.get()}) {
                m->capture(0, inA);
                m->capture(1, inB);
            }
            mixed->render(0, outA);
            mixed->render(1, outB);
            refA->render(0, refOutA);
            refA->render(1, refAOutB);
            refB->render(0, refBOutA);
            refB->render(1, refBOut);
            for (unsigned n = 0; n < period; ++n)
                check(same(outA[n], refOutA[n]), "route A native gate tail stayed bit-exact across B edits");
            bool bExact = true;
            for (unsigned n = 0; n < period; ++n)
                bExact = bExact && same(outB[n], refBOut[n]);
            if (i < 13) check(bExact, "route B remains exact through its own gate edit");
            if (i >= 13 && i < 16 && !bExact) bChanged = true;
            if (i >= 21) check(bExact, "route B filter history resumes continuously after neutral");
            if (i >= 12 && std::abs(outA.back().l) > 0.001f) aTail = true;
        }
        check(aTail, "route A native gate tail was observable during B edits");
        check(bChanged, "route B neutral voiceColor edit actually changed route B");
    }
}

void compressorReductionReading() {
    constexpr float threshold = 0.12589254f; // The channel compressor's -18 dBFS knee.
    const auto steady = [threshold](float level) {
        return level <= threshold ? 1.0f : std::pow(threshold / level, 2.0f / 3.0f);
    };
    auto mixer = std::make_unique<Mixer>();
    Matrix s;
    s.inputs = 2;
    s.outputs = 2;
    s.sends[0][0] = {1, 1};
    s.sends[1][1] = {1, 1}; // Separate buses: output 0 carries the compressed input only.
    s.processing[0].compressor = true; // Input 1 compresses; input 2 stays off.
    mixer->apply(s);

    // Before any audio, every reading is unavailable.
    auto meters = mixer->readMeters();
    check(!meters.compressorLive[0] && !meters.compressorLive[1],
          "compressor reading unavailable before audio");

    Block quiet, hot, out;
    quiet.fill({0.05f, 0.05f});
    hot.fill({0.5f, 0.5f});
    // A sub-threshold block is live but applies no reduction; a disabled
    // compressor on another input stays unavailable.
    mixer->capture(0, quiet);
    mixer->capture(1, quiet);
    meters = mixer->readMeters();
    check(meters.compressorLive[0], "enabled compressor reports live");
    check(!meters.compressorLive[1], "disabled compressor stays unavailable");
    check(meters.compressorGain[0] == 1.0f, "sub-threshold block has no reduction");

    // A sustained hot block converges to the 3:1 curve. The reading is the
    // gain actually applied, and the rendered output confirms it.
    float previous = 1.0f;
    for (int i = 0; i < 40; ++i) {
        mixer->capture(0, hot);
        mixer->capture(1, hot);
        const auto reading = mixer->readMeters();
        check(reading.compressorLive[0], "hot block stays live");
        check(reading.compressorGain[0] <= previous + 1e-6f, "reduction never increases while hot");
        previous = reading.compressorGain[0];
    }
    const float expected = steady(0.5f);
    check(std::abs(previous - expected) < 1e-4f, "reading converges to the applied 3:1 gain");
    mixer->capture(0, hot);
    mixer->render(0, out);
    check(std::abs(out.back().l - 0.5f * expected) < 1e-4f,
          "output equals input times the reported gain");

    // Bypassing mid-run clears the state: unavailable, never a stale number.
    s.processing[0].compressor = false;
    mixer->apply(s);
    mixer->capture(0, hot);
    meters = mixer->readMeters();
    check(!meters.compressorLive[0], "bypassed compressor reports unavailable");
    check(meters.compressorGain[0] == 1.0f, "bypassed reading carries no stale reduction");

    // Re-enabling starts from no reduction, without old history.
    s.processing[0].compressor = true;
    mixer->apply(s);
    mixer->capture(0, quiet);
    meters = mixer->readMeters();
    check(meters.compressorLive[0] && meters.compressorGain[0] == 1.0f,
          "re-enable clears prior history");

    // A hard mute keeps the audio path silent; the reading stays input-side
    // like the existing pre-mute peaks.
    s.sends[0][0] = {};
    mixer->apply(s);
    for (int i = 0; i < 40; ++i) {
        mixer->capture(0, hot);
        mixer->render(0, out);
    }
    check(out.back().l == 0 && out.back().r == 0, "muted bus stays silent");
    meters = mixer->readMeters();
    check(meters.compressorLive[0], "mute leaves the input-side reading live");

    // A reset clears the reading with the channel history.
    s.sends[0][0] = {1, 1};
    mixer->apply(s);
    mixer->finishInput(0);
    meters = mixer->readMeters();
    check(!meters.compressorLive[0] && meters.compressorGain[0] == 0.0f,
          "reset clears the compressor reading");
    mixer->capture(0, hot);
    meters = mixer->readMeters();
    check(meters.compressorLive[0] && meters.compressorGain[0] > 0.0f &&
              meters.compressorGain[0] < 1.0f,
          "fresh audio reports live again");
}

} // namespace

int main(int argc, char** argv) {
    signalPaths();
    rndListenerFailuresPreserveNativeState();
    approvedNativeProjectionValidation();
    plannedOutputAlignment();
    plannedMergeSplitLimiterIsolation();
    plannedNativeMaxAndChainedScope();
    plannedStagedMultiOutputPlayback();
    approvedPlanFailureKeepsNativeFallback();
    outputAlignment();
    replacementHistory();
    channelModes();
    channelRemapResetsDynamics();
    gateSettings();
    gateShapeContinuity();
    gateRestartRecovery();
    isolatedRouteBitExact();
    gateAndVoiceColorRouteIsolation();
    compressorReductionReading();
    protection();
    midBlockPeak();
    captureDiagnostics();
    passthroughCapture();
    peakParity();
    steadyReads();
    silentBus();
    longPeriods();
    // The optional accelerated run passes the 32-bit sample counter boundary.
    clocks(argc == 2 && std::string_view(argv[1]) == "--extended" ? 26 * 3600 * 100 : 30000);
    std::cout << "Mixer passed. Stereo, mono, swap, mute flush, 8 x 8, gate, compressor gain reduction, filters, limiter and clock drift.\n";
}
