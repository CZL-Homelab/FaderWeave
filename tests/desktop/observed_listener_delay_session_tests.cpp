// SPDX-License-Identifier: AGPL-3.0-only
// Single-TU, synthetic, device-free checks for fw::ObservedListenerDelaySession.
// Compile directly with g++ -std=c++20 -Iapps/native.
#include "audio/observed_listener_delay_session.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <limits>
#include <span>
#include <type_traits>
#include <vector>

using namespace fw;
using fw::listener_provenance::InputId;
using fw::listener_provenance::ListenerConfig;
using LA = LatencyAlignment;
using Node = LA::Node;
using NodeClass = LA::NodeClass;

template <typename T>
concept HasSetOpenMask = requires(T& t) { t.setOpenMask(0u, 0u); };
static_assert(!HasSetOpenMask<ObservedListenerDelaySession>);
static_assert(!std::is_copy_constructible_v<ObservedListenerDelaySession>);
static_assert(!std::is_move_constructible_v<ObservedListenerDelaySession>);

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { ++failures; \
    std::cerr << __FILE__ << ':' << __LINE__ << ": CHECK failed: " #cond "\n"; } } while (0)

static ListenerConfig trusted(unsigned listener) {
    return ListenerConfig{listener, true, true};
}

static Node nd(unsigned id, NodeClass kind, unsigned proc = 0) {
    return Node{id, kind, LA::Clock{48000, 1}, proc, 0, false};
}

static LA::Plan delayPlan(unsigned proc) {
    return LA::compute(
        {nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, proc),
         nd(3, NodeClass::passthrough)},
        {{1, 3}, {2, 3}});
}

static Matrix probeMatrix() {
    Matrix matrix;
    matrix.inputs = 5;
    matrix.outputs = 4;
    return matrix;
}

static void open(Matrix& matrix, InputId input, unsigned listener) {
    matrix.sends[static_cast<unsigned>(input)][listener - 1] = Frame{1.0f, 1.0f};
}

static std::vector<Frame> impulse(std::size_t n) {
    std::vector<Frame> block(n, Frame{0.0f, 0.0f});
    block[0] = Frame{1.0f, 0.5f};
    return block;
}

using Binding = ObservedListenerDelaySession::EdgeSourceBinding;
static std::vector<Binding> bindBoth(InputId source) {
    return {{1, 3, source}, {2, 3, source}};
}

template <typename T>
concept HasConfigureWithoutVersion = requires(
    T& t, const Matrix& m, const ListenerConfig& c,
    const LA::Plan& p, std::span<const Binding> b) {
    t.configure(0u, m, c, p, b);
};
static_assert(!HasConfigureWithoutVersion<ObservedListenerDelaySession>);

static long firstNonzero(const std::vector<Frame>& v) {
    for (std::size_t i = 0; i < v.size(); ++i)
        if (std::fabs(v[i].l) > 0.5f) return static_cast<long>(i);
    return -1;
}

static std::vector<Frame> run(ObservedListenerDelaySession& session, unsigned slot,
                              const ObservedListenerDelaySession::Ticket& ticket,
                              InputId source, const std::vector<Frame>& input) {
    std::vector<Frame> output(input.size(), Frame{0.0f, 0.0f});
    const bool ok = session.process(slot, ticket, source, 1, 3, input, output);
    CHECK(ok);
    return ok ? output : std::vector<Frame>{};
}

static void expectRefused(ObservedListenerDelaySession& session, unsigned slot,
                          const ObservedListenerDelaySession::Ticket& ticket,
                          InputId source) {
    std::vector<Frame> output(16, Frame{9.0f, 9.0f});
    CHECK(!session.process(slot, ticket, source, 1, 3, impulse(16), output));
    CHECK(output.front().l == 9.0f && output.back().r == 9.0f);
}

int main() {
    // Two independent listener lanes with different synthetic delays, both
    // configured only from active sends in the actual Matrix snapshot.
    {
        ObservedListenerDelaySession session;
        CHECK(ObservedListenerDelaySession::kLaneCount == 2);
        CHECK(!session.configured(0) && !session.configured(1) &&
              !session.configured(2));
        CHECK(session.highestControlVersion(0) == 0 &&
              session.highestControlVersion(1) == 0);
        expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);

        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        // Version 0 is the initial sentinel on each lane, never a new command.
        CHECK(!session.configure(0, 0, matrix, trusted(1), delayPlan(37),
                                 bindBoth(InputId::HostMic)));
        CHECK(!session.configured(0) && session.epoch(0) == 0 &&
              session.highestControlVersion(0) == 0);
        CHECK(!session.configured(1) && session.epoch(1) == 0 &&
              session.highestControlVersion(1) == 0);

        CHECK(session.configure(0, 1, matrix, trusted(1), delayPlan(37),
                                bindBoth(InputId::HostMic)));
        // Lane 1 still rejects its initial zero independently of Lane 0.
        CHECK(!session.configure(1, 0, matrix, trusted(2), delayPlan(11),
                                 bindBoth(InputId::HostMic)));
        CHECK(!session.configured(1) && session.epoch(1) == 0 &&
              session.highestControlVersion(1) == 0);
        CHECK(session.configured(0) && session.epoch(0) == 1 &&
              session.highestControlVersion(0) == 1);

        CHECK(session.configure(1, 1, matrix, trusted(2), delayPlan(11),
                                bindBoth(InputId::HostMic)));
        CHECK(session.configured(0) && session.configured(1));
        CHECK(session.epoch(0) == 1 && session.epoch(1) == 1);
        CHECK(session.highestControlVersion(0) == 1 &&
              session.highestControlVersion(1) == 1);
        CHECK(session.allowedMask(0) == (1u << static_cast<unsigned>(InputId::HostMic)));
        CHECK(session.allowedMask(1) == (1u << static_cast<unsigned>(InputId::HostMic)));
        CHECK(session.openMask(0) == session.allowedMask(0));
        CHECK(session.openMask(1) == session.allowedMask(1));

        std::vector<Frame> lane0Out(20, Frame{0.0f, 0.0f});
        std::vector<Frame> lane1Out(20, Frame{0.0f, 0.0f});
        CHECK(session.process(0, session.currentTicket(0), InputId::HostMic, 1, 3,
                              impulse(20), lane0Out));
        CHECK(session.process(1, session.currentTicket(1), InputId::HostMic, 1, 3,
                              impulse(20), lane1Out));
        CHECK(firstNonzero(lane0Out) == -1); // Delay 37 has not surfaced yet.
        CHECK(firstNonzero(lane1Out) == 11); // Delay 11 surfaced independently.
        const auto lane0Tail = run(session, 0, session.currentTicket(0), InputId::HostMic,
                                   impulse(64));
        CHECK(firstNonzero(lane0Tail) == 17); // Old Lane 0 impulse at 37 - 20.
        const auto lane1Fresh = run(session, 1, session.currentTicket(1), InputId::HostMic,
                                    impulse(64));
        CHECK(firstNonzero(lane1Fresh) == 11);
    }

    // Replacing a lane's active source requires a new valid observed Matrix
    // configuration under a strictly newer lane controlVersion. The old epoch
    // is rejected, the new epoch uses only the new source and starts reset;
    // the other lane keeps its version, epoch and history.
    {
        ObservedListenerDelaySession session;
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        CHECK(session.configure(0, 1, matrix, trusted(1), delayPlan(37),
                                bindBoth(InputId::HostMic)));
        CHECK(session.configure(1, 5, matrix, trusted(2), delayPlan(11),
                                bindBoth(InputId::HostMic)));
        const auto oldEpoch0 = session.epoch(0);
        const auto oldEpoch1 = session.epoch(1);
        const auto oldTicket0 = session.currentTicket(0);
        const auto oldTicket1 = session.currentTicket(1);
        CHECK(oldTicket0.epoch == oldEpoch0 && oldTicket1.epoch == oldEpoch1);

        // Leave pending history on both lanes before Lane 0 is replaced.
        std::vector<Frame> pending0(20, Frame{0.0f, 0.0f});
        std::vector<Frame> pending1(5, Frame{0.0f, 0.0f});
        CHECK(session.process(0, oldTicket0, InputId::HostMic, 1, 3,
                              impulse(20), pending0));
        CHECK(session.process(1, oldTicket1, InputId::HostMic, 1, 3,
                              impulse(5), pending1));
        CHECK(firstNonzero(pending0) == -1 && firstNonzero(pending1) == -1);

        // Lane 0 column now observes PhoneMic only; Lane 1 still observes HostMic.
        Matrix replaced = probeMatrix();
        open(replaced, InputId::PhoneMic, 1);
        open(replaced, InputId::HostMic, 2);
        CHECK(session.configure(0, 2, replaced, trusted(1), delayPlan(37),
                                bindBoth(InputId::PhoneMic)));
        CHECK(session.configured(0));
        CHECK(session.epoch(0) == oldTicket0.epoch + 1);
        CHECK(session.highestControlVersion(0) == 2);
        const unsigned phoneBit = 1u << static_cast<unsigned>(InputId::PhoneMic);
        CHECK(session.allowedMask(0) == phoneBit);
        CHECK(session.openMask(0) == phoneBit);

        // Other lane's version, epoch and observed authorization are untouched.
        CHECK(session.configured(1));
        CHECK(session.highestControlVersion(1) == 5);
        CHECK(session.epoch(1) == oldEpoch1);
        CHECK(session.allowedMask(1) ==
              (1u << static_cast<unsigned>(InputId::HostMic)));

        // Old Lane 0 epoch is refused for both old and new sources, no publish.
        expectRefused(session, 0, oldTicket0, InputId::HostMic);
        expectRefused(session, 0, oldTicket0, InputId::PhoneMic);
        // Current epoch still refuses the replaced source and publishes nothing.
        expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);

        // New source works under the new epoch and starts from clear history.
        const auto fresh = run(session, 0, session.currentTicket(0), InputId::PhoneMic,
                               impulse(64));
        CHECK(firstNonzero(fresh) == 37);

        // Lane 1's pending 5-frame impulse survived Lane 0's replacement.
        const auto lane1Tail = run(session, 1, oldTicket1, InputId::HostMic,
                                   impulse(64));
        CHECK(firstNonzero(lane1Tail) == 6); // Delay 11 - 5 pending.
    }

    // Closing the active source makes the configuration invalid: the lane is
    // explicitly invalidated and reset. Replaying the old already-open Matrix
    // under the old or consumed version must fail closed and never reopen the
    // source; only a genuinely newer version with a fresh value recovers, and
    // the other lane remains configured with its history intact.
    {
        ObservedListenerDelaySession session;
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        CHECK(session.configure(0, 5, matrix, trusted(1), delayPlan(37),
                                bindBoth(InputId::HostMic)));
        CHECK(session.configure(1, 10, matrix, trusted(2), delayPlan(11),
                                bindBoth(InputId::HostMic)));
        const auto oldEpoch0 = session.epoch(0);
        const auto oldEpoch1 = session.epoch(1);
        const auto oldTicket0 = session.currentTicket(0);
        const auto oldTicket1 = session.currentTicket(1);
        CHECK(oldTicket0.epoch == oldEpoch0 && oldTicket1.epoch == oldEpoch1);

        std::vector<Frame> pending0(20, Frame{0.0f, 0.0f});
        std::vector<Frame> pending1(5, Frame{0.0f, 0.0f});
        CHECK(session.process(0, oldTicket0, InputId::HostMic, 1, 3,
                              impulse(20), pending0));
        CHECK(session.process(1, oldTicket1, InputId::HostMic, 1, 3,
                              impulse(5), pending1));

        // Host -> L1 closed; Lane 1's Host -> L2 send stays open.
        Matrix closed = probeMatrix();
        open(closed, InputId::HostMic, 2);
        CHECK(!session.configure(0, 6, closed, trusted(1), delayPlan(37),
                                 bindBoth(InputId::HostMic)));
        CHECK(!session.configured(0));
        CHECK(session.epoch(0) == oldTicket0.epoch + 1); // Explicit reset/epoch advance.
        CHECK(session.highestControlVersion(0) == 6);
        CHECK(session.openMask(0) == 0 && session.allowedMask(0) == 0);
        expectRefused(session, 0, oldTicket0, InputId::HostMic);
        expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);

        // Replay the old already-open Matrix with the stale old version.
        CHECK(!session.configure(0, 5, matrix, trusted(1), delayPlan(37),
                                 bindBoth(InputId::HostMic)));
        CHECK(!session.configured(0));
        CHECK(session.openMask(0) == 0 && session.allowedMask(0) == 0);
        CHECK(session.highestControlVersion(0) == 6);
        expectRefused(session, 0, oldTicket0, InputId::HostMic);
        expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);

        // Duplicate of the failed closing version is equally stale and cannot
        // reopen even the old already-open Matrix.
        CHECK(!session.configure(0, 6, matrix, trusted(1), delayPlan(37),
                                 bindBoth(InputId::HostMic)));
        CHECK(!session.configured(0));
        CHECK(session.openMask(0) == 0 && session.allowedMask(0) == 0);
        CHECK(session.highestControlVersion(0) == 6);
        expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);

        // Genuine new version with a new observed value recovers Lane 0 only.
        Matrix recovered = probeMatrix();
        open(recovered, InputId::PhoneMic, 1);
        open(recovered, InputId::HostMic, 2);
        const auto closedEpoch0 = session.epoch(0);
        CHECK(session.configure(0, 7, recovered, trusted(1), delayPlan(37),
                                bindBoth(InputId::PhoneMic)));
        CHECK(session.configured(0));
        CHECK(session.epoch(0) == closedEpoch0 + 1);
        CHECK(session.highestControlVersion(0) == 7);
        const unsigned phoneBit = 1u << static_cast<unsigned>(InputId::PhoneMic);
        CHECK(session.allowedMask(0) == phoneBit);
        CHECK(session.openMask(0) == phoneBit);
        expectRefused(session, 0, oldTicket0, InputId::HostMic);
        expectRefused(session, 0, oldTicket0, InputId::PhoneMic);
        expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);
        const auto lane0Fresh = run(session, 0, session.currentTicket(0), InputId::PhoneMic,
                                    impulse(64));
        CHECK(firstNonzero(lane0Fresh) == 37);

        CHECK(session.configured(1));
        CHECK(session.highestControlVersion(1) == 10);
        CHECK(session.epoch(1) == oldEpoch1);
        CHECK(session.allowedMask(1) ==
              (1u << static_cast<unsigned>(InputId::HostMic)));
        const auto lane1Tail = run(session, 1, oldTicket1, InputId::HostMic,
                                   impulse(64));
        CHECK(firstNonzero(lane1Tail) == 6);
    }

    // Guest previews reject the unverified OBS return: a previously usable
    // plan with a pending impulse cannot keep publishing after the return is
    // added, and rebinding on a fresh generation with a different synthetic
    // signal/delay must not contain the old tail.
    {
        ObservedListenerDelaySession session;
        Matrix clean = probeMatrix();
        open(clean, InputId::HostMic, 3);
        CHECK(session.configure(0, 1, clean, trusted(3), delayPlan(37),
                                bindBoth(InputId::HostMic)));
        const auto oldEpoch = session.epoch(0);
        const auto oldTicket = session.currentTicket(0);
        std::vector<Frame> pending(20, Frame{0.0f, 0.0f});
        pending[0] = Frame{1.0f, 0.5f};
        CHECK(session.process(0, oldTicket, InputId::HostMic, 1, 3,
                              pending, pending)); // In-place old pending tail.

        Matrix withReturn = probeMatrix();
        open(withReturn, InputId::HostMic, 3);
        open(withReturn, InputId::ObsReturn, 3);
        CHECK(!session.configure(0, 2, withReturn, trusted(3), delayPlan(37),
                                 bindBoth(InputId::HostMic)));
        CHECK(!session.configured(0));
        CHECK(session.epoch(0) == oldEpoch + 1);
        CHECK(session.highestControlVersion(0) == 2);
        CHECK(session.openMask(0) == 0 && session.allowedMask(0) == 0);
        expectRefused(session, 0, oldTicket, InputId::HostMic);
        expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);

        // Rebind only after the return is removed, with a different delay and
        // a different impulse (negative left / positive right).
        CHECK(session.configure(0, 3, clean, trusted(3), delayPlan(11),
                                bindBoth(InputId::HostMic)));
        CHECK(session.configured(0));
        std::vector<Frame> fresh(64, Frame{0.0f, 0.0f});
        fresh[0] = Frame{-0.75f, 0.25f};
        std::vector<Frame> out(64, Frame{0.0f, 0.0f});
        CHECK(session.process(0, session.currentTicket(0), InputId::HostMic, 1, 3, fresh, out));
        CHECK(firstNonzero(out) == 11);
        CHECK(out[11].l == -0.75f && out[11].r == 0.25f);
        CHECK(out[17].l == 0.0f && out[17].r == 0.0f); // Old 37-frame tail at 17 is gone.
        expectRefused(session, 0, oldTicket, InputId::HostMic);
        const auto futureTicket = ObservedListenerDelaySession::Ticket{
            oldTicket.owner, oldTicket.lane, oldEpoch + 1};
        expectRefused(session, 0, futureTicket, InputId::HostMic);
    }

    // An unknown source attribution (invalid InputId) on a new control
    // version invalidates the old plan and cannot reuse its pending delay.
    {
        ObservedListenerDelaySession session;
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        CHECK(session.configure(0, 1, matrix, trusted(1), delayPlan(37),
                                bindBoth(InputId::HostMic)));
        const auto oldEpoch = session.epoch(0);
        const auto oldTicket = session.currentTicket(0);
        std::vector<Frame> pending(15, Frame{0.0f, 0.0f});
        pending[0] = Frame{1.0f, 0.5f};
        CHECK(session.process(0, oldTicket, InputId::HostMic, 1, 3,
                              pending, pending));
        const std::vector<Binding> unknown = {
            {1, 3, static_cast<InputId>(99)}, {2, 3, InputId::HostMic}};
        CHECK(!session.configure(0, 2, matrix, trusted(1), delayPlan(37), unknown));
        CHECK(!session.configured(0));
        CHECK(session.epoch(0) == oldEpoch + 1);
        CHECK(session.highestControlVersion(0) == 2);
        expectRefused(session, 0, oldTicket, InputId::HostMic);
        expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);
        CHECK(session.configure(0, 3, matrix, trusted(1), delayPlan(11),
                                bindBoth(InputId::HostMic)));
        std::vector<Frame> out = run(session, 0, session.currentTicket(0), InputId::HostMic,
                                     impulse(64));
        CHECK(firstNonzero(out) == 11);
        CHECK(out[22].l == 0.0f && out[22].r == 0.0f); // Old 37-frame tail at 22 gone.
    }

    // UINT64_MAX is a valid final new control version. After it succeeds,
    // wrapping to 0, repeating MAX or presenting a lower version must revoke
    // that lane's authorization instead of continuing it; the other lane can
    // still produce normally under its own version and history.
    {
        using ControlVersion = ObservedListenerDelaySession::ControlVersion;
        constexpr ControlVersion kMax = std::numeric_limits<ControlVersion>::max();
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);

        for (const ControlVersion stale : {ControlVersion{0}, kMax, kMax - 1}) {
            ObservedListenerDelaySession session;
            CHECK(session.configure(0, kMax, matrix, trusted(1), delayPlan(37),
                                    bindBoth(InputId::HostMic)));
            CHECK(session.configured(0));
            CHECK(session.epoch(0) == 1);
            CHECK(session.highestControlVersion(0) == kMax);
            CHECK(session.configure(1, 7, matrix, trusted(2), delayPlan(11),
                                    bindBoth(InputId::HostMic)));
            const auto lane0Epoch = session.epoch(0);
            const auto lane1Epoch = session.epoch(1);
            const auto lane0Ticket = session.currentTicket(0);
            const auto lane1Ticket = session.currentTicket(1);
            std::vector<Frame> lane1Pending(5, Frame{0.0f, 0.0f});
            CHECK(session.process(1, lane1Ticket, InputId::HostMic, 1, 3,
                                  impulse(5), lane1Pending));
            const auto lane0Fresh = run(session, 0, lane0Ticket, InputId::HostMic,
                                        impulse(64));
            CHECK(firstNonzero(lane0Fresh) == 37);

            CHECK(!session.configure(0, stale, matrix, trusted(1), delayPlan(37),
                                     bindBoth(InputId::HostMic)));
            CHECK(!session.configured(0));
            CHECK(session.epoch(0) == lane0Epoch + 1);
            CHECK(session.highestControlVersion(0) == kMax);
            CHECK(session.openMask(0) == 0 && session.allowedMask(0) == 0);
            expectRefused(session, 0, lane0Ticket, InputId::HostMic);
            expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);

            CHECK(session.configured(1));
            CHECK(session.epoch(1) == lane1Epoch);
            CHECK(session.highestControlVersion(1) == 7);
            CHECK(session.allowedMask(1) ==
                  (1u << static_cast<unsigned>(InputId::HostMic)));
            const auto lane1Tail = run(session, 1, lane1Ticket, InputId::HostMic,
                                       impulse(64));
            CHECK(firstNonzero(lane1Tail) == 6); // 5 pending samples, delay 11.
        }
    }

    // beginEpoch preserves the observed mask while active, and after a failed
    // or stale configure() it cannot reactivate an invalidated lane or bypass
    // the observed mask to publish from an excluded/old source.
    {
        ObservedListenerDelaySession session;
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        const unsigned hostBit = 1u << static_cast<unsigned>(InputId::HostMic);
        CHECK(session.configure(0, 1, matrix, trusted(1), delayPlan(37),
                                bindBoth(InputId::HostMic)));
        CHECK(session.configure(1, 1, matrix, trusted(2), delayPlan(11),
                                bindBoth(InputId::HostMic)));
        const auto lane1Epoch = session.epoch(1);
        const auto lane1Ticket = session.currentTicket(1);

        const auto beforeReset = session.epoch(0);
        CHECK(session.beginEpoch(0));
        CHECK(session.configured(0));
        CHECK(session.epoch(0) == beforeReset + 1);
        CHECK(session.allowedMask(0) == hostBit && session.openMask(0) == hostBit);
        expectRefused(session, 0, session.currentTicket(0), InputId::PhoneMic);
        const auto afterReset = run(session, 0, session.currentTicket(0), InputId::HostMic,
                                    impulse(64));
        CHECK(firstNonzero(afterReset) == 37);

        // Duplicate version invalidates Lane 0; beginEpoch must stay refused.
        const auto oldLane0Ticket = session.currentTicket(0);
        CHECK(oldLane0Ticket.valid());
        CHECK(!session.configure(0, 1, matrix, trusted(1), delayPlan(37),
                                 bindBoth(InputId::HostMic)));
        CHECK(!session.configured(0));
        const auto invalidatedEpoch = session.epoch(0);
        CHECK(!session.beginEpoch(0));
        CHECK(!session.beginEpoch(0));
        CHECK(session.epoch(0) == invalidatedEpoch);
        CHECK(!session.currentTicket(0).valid());
        CHECK(session.highestControlVersion(0) == 1);
        CHECK(session.openMask(0) == 0 && session.allowedMask(0) == 0);
        const auto currentEpochTicket = ObservedListenerDelaySession::Ticket{
            oldLane0Ticket.owner, oldLane0Ticket.lane, invalidatedEpoch};
        const auto futureEpochTicket = ObservedListenerDelaySession::Ticket{
            oldLane0Ticket.owner, oldLane0Ticket.lane, invalidatedEpoch + 1};
        expectRefused(session, 0, oldLane0Ticket, InputId::HostMic);
        expectRefused(session, 0, currentEpochTicket, InputId::HostMic);
        expectRefused(session, 0, futureEpochTicket, InputId::HostMic);
        expectRefused(session, 0, currentEpochTicket, InputId::PhoneMic);

        CHECK(session.configured(1));
        CHECK(session.epoch(1) == lane1Epoch);
        CHECK(session.highestControlVersion(1) == 1);
        const auto lane1Fresh = run(session, 1, lane1Ticket, InputId::HostMic,
                                    impulse(64));
        CHECK(firstNonzero(lane1Fresh) == 11);
    }

    // Every invalid configuration on a previously valid lane revokes its old
    // authorization and clears its history, while Lane 1 stays untouched.
    // Failed new versions are consumed: they cannot be retried as recovery.
    {
        ObservedListenerDelaySession session;
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        CHECK(session.configure(1, 100, matrix, trusted(2), delayPlan(11),
                                bindBoth(InputId::HostMic)));
        const auto lane1Epoch = session.epoch(1);
        const auto lane1Ticket = session.currentTicket(1);
        std::vector<Frame> lane1Pending(5, Frame{0.0f, 0.0f});
        CHECK(session.process(1, lane1Ticket, InputId::HostMic, 1, 3,
                              impulse(5), lane1Pending));

        ObservedListenerDelaySession::ControlVersion lane0Version = 0;
        const auto nextLane0Version = [&]() {
            return ++lane0Version;
        };
        const auto reactivateLane0 = [&]() {
            const auto version = nextLane0Version();
            CHECK(session.configure(0, version, matrix, trusted(1), delayPlan(37),
                                    bindBoth(InputId::HostMic)));
            CHECK(session.highestControlVersion(0) == version);
            const auto ticket0 = session.currentTicket(0);
            CHECK(ticket0.valid());
            std::vector<Frame> pending(20, Frame{0.0f, 0.0f});
            CHECK(session.process(0, ticket0, InputId::HostMic, 1, 3,
                                  impulse(20), pending));
            return ticket0;
        };

        // Untrusted listener config.
        {
            const auto oldTicket0 = reactivateLane0();
            const auto version = nextLane0Version();
            CHECK(!session.configure(0, version, matrix, ListenerConfig{1, false, true},
                                     delayPlan(37), bindBoth(InputId::HostMic)));
            CHECK(!session.configured(0));
            CHECK(session.epoch(0) == oldTicket0.epoch + 1);
            CHECK(session.highestControlVersion(0) == version);
            CHECK(session.allowedMask(0) == 0);
            expectRefused(session, 0, oldTicket0, InputId::HostMic);
            expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);
            CHECK(session.epoch(1) == lane1Epoch);
            CHECK(session.highestControlVersion(1) == 100);
        }

        // Wrong real Matrix shape.
        {
            const auto oldTicket0 = reactivateLane0();
            Matrix badShape = probeMatrix();
            badShape.inputs = 4;
            open(badShape, InputId::HostMic, 1);
            const auto version = nextLane0Version();
            CHECK(!session.configure(0, version, badShape, trusted(1), delayPlan(37),
                                     bindBoth(InputId::HostMic)));
            CHECK(!session.configured(0));
            CHECK(session.epoch(0) == oldTicket0.epoch + 1);
            CHECK(session.highestControlVersion(0) == version);
            expectRefused(session, 0, oldTicket0, InputId::HostMic);
            expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);
            CHECK(session.epoch(1) == lane1Epoch);
        }

        // Bound source not active in the observed Matrix column.
        {
            const auto oldTicket0 = reactivateLane0();
            Matrix phoneOnly = probeMatrix();
            open(phoneOnly, InputId::PhoneMic, 1);
            open(phoneOnly, InputId::HostMic, 2);
            const auto version = nextLane0Version();
            CHECK(!session.configure(0, version, phoneOnly, trusted(1), delayPlan(37),
                                     bindBoth(InputId::HostMic)));
            CHECK(!session.configured(0));
            CHECK(session.epoch(0) == oldTicket0.epoch + 1);
            CHECK(session.highestControlVersion(0) == version);
            expectRefused(session, 0, oldTicket0, InputId::HostMic);
            expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);
            CHECK(session.epoch(1) == lane1Epoch);
        }

        // Forbidden self route fails real Interview isolation.
        {
            Matrix l3Clean = probeMatrix();
            open(l3Clean, InputId::HostMic, 1);
            open(l3Clean, InputId::HostMic, 3);
            open(l3Clean, InputId::HostMic, 2);
            const auto cleanVersion = nextLane0Version();
            CHECK(session.configure(0, cleanVersion, l3Clean, trusted(3), delayPlan(37),
                                    bindBoth(InputId::HostMic)));
            const auto oldTicket0 = session.currentTicket(0);
            CHECK(oldTicket0.valid());
            std::vector<Frame> pending(20, Frame{0.0f, 0.0f});
            CHECK(session.process(0, oldTicket0, InputId::HostMic, 1, 3,
                                  impulse(20), pending));
            Matrix selfRoute = probeMatrix();
            open(selfRoute, InputId::HostMic, 3);
            open(selfRoute, InputId::PhoneMic, 3); // Phone -> phone L3 feedback.
            open(selfRoute, InputId::HostMic, 2);
            const auto selfVersion = nextLane0Version();
            CHECK(!session.configure(0, selfVersion, selfRoute, trusted(3), delayPlan(37),
                                     bindBoth(InputId::HostMic)));
            CHECK(!session.configured(0));
            CHECK(session.epoch(0) == oldTicket0.epoch + 1);
            CHECK(session.highestControlVersion(0) == selfVersion);
            expectRefused(session, 0, oldTicket0, InputId::HostMic);
            expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);
            CHECK(session.epoch(1) == lane1Epoch);
        }

        // Invalid plan after an otherwise valid observed Matrix; the failed
        // version stays consumed even when the Matrix/plan become valid again.
        {
            const auto oldTicket0 = reactivateLane0();
            const auto version = nextLane0Version();
            CHECK(!session.configure(0, version, matrix, trusted(1), LA::compute({}, {}),
                                     bindBoth(InputId::HostMic)));
            CHECK(!session.configured(0));
            CHECK(session.epoch(0) == oldTicket0.epoch + 1);
            CHECK(session.highestControlVersion(0) == version);
            expectRefused(session, 0, oldTicket0, InputId::HostMic);
            expectRefused(session, 0, session.currentTicket(0), InputId::HostMic);
            CHECK(!session.configure(0, version, matrix, trusted(1), delayPlan(37),
                                     bindBoth(InputId::HostMic)));
            CHECK(!session.configured(0));
            CHECK(session.highestControlVersion(0) == version);
            CHECK(session.epoch(1) == lane1Epoch);
        }

        // Out-of-range slot touches neither lane or version mark.
        const auto lane0VersionBefore = session.highestControlVersion(0);
        CHECK(!session.configure(2, 999999, matrix, trusted(1), delayPlan(37),
                                 bindBoth(InputId::HostMic)));
        CHECK(session.highestControlVersion(2) == 0);
        CHECK(session.highestControlVersion(0) == lane0VersionBefore);
        CHECK(session.highestControlVersion(1) == 100);
        CHECK(session.epoch(1) == lane1Epoch);
        const auto lane1Tail = run(session, 1, lane1Ticket, InputId::HostMic,
                                   impulse(64));
        CHECK(firstNonzero(lane1Tail) == 6); // Lane 1 history survived all.
    }

    // Owner-bound tickets distinguish independent observed sessions that
    // share slot, control version and epoch, reject foreign and cross-lane
    // tickets, and preserve own-distinct synthetic pulses and histories.
    {
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        ObservedListenerDelaySession a, b;
        CHECK(a.configure(0, 1, matrix, trusted(1), delayPlan(37),
                          bindBoth(InputId::HostMic)));
        CHECK(a.configure(1, 1, matrix, trusted(2), delayPlan(11),
                          bindBoth(InputId::HostMic)));
        CHECK(b.configure(0, 1, matrix, trusted(2), delayPlan(11),
                          bindBoth(InputId::HostMic)));
        const auto a0 = a.currentTicket(0);
        const auto a1 = a.currentTicket(1);
        const auto b0 = b.currentTicket(0);
        CHECK(a0.valid() && a1.valid() && b0.valid());
        CHECK(a0.epoch == 1 && a1.epoch == 1 && b0.epoch == 1);
        CHECK(a0.lane == 0 && a1.lane == 1 && b0.lane == 0);
        CHECK(a0.owner == a1.owner && a0.owner != b0.owner);
        CHECK(a0 != b0 && a0 != a1);

        // Foreign owner and cross-lane tickets are refused without publish.
        std::vector<Frame> untouched(16, Frame{9.0f, 9.0f});
        CHECK(!a.process(0, b0, InputId::HostMic, 1, 3, impulse(16), untouched));
        CHECK(untouched.front().l == 9.0f && untouched.back().r == 9.0f);
        CHECK(!b.process(0, a0, InputId::HostMic, 1, 3, impulse(16), untouched));
        CHECK(untouched.front().l == 9.0f && untouched.back().r == 9.0f);
        CHECK(!a.process(0, a1, InputId::HostMic, 1, 3, impulse(16), untouched));
        CHECK(untouched.front().l == 9.0f && untouched.back().r == 9.0f);
        CHECK(!a.process(1, a0, InputId::HostMic, 1, 3, impulse(16), untouched));
        CHECK(untouched.front().l == 9.0f && untouched.back().r == 9.0f);

        // Own tickets process independent synthetic pulses and delays.
        const auto outA0 = run(a, 0, a0, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(outA0) == 37);
        std::vector<Frame> pulseB(64, Frame{0.0f, 0.0f});
        pulseB[0] = Frame{-0.75f, 0.25f};
        const auto outB0 = run(b, 0, b0, InputId::HostMic, pulseB);
        CHECK(firstNonzero(outB0) == 11);
        CHECK(outB0[11].l == -0.75f && outB0[11].r == 0.25f);
        const auto outA1 = run(a, 1, a1, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(outA1) == 11);

        // Stale ticket after beginEpoch is refused; fresh same-owner works.
        const auto staleA0 = a.currentTicket(0);
        CHECK(a.beginEpoch(0));
        const auto freshA0 = a.currentTicket(0);
        CHECK(freshA0.valid() && freshA0 != staleA0 &&
              freshA0.owner == staleA0.owner && freshA0.lane == 0 &&
              freshA0.epoch == staleA0.epoch + 1);
        CHECK(a.currentTicket(1) == a1);
        std::vector<Frame> staleOut(16, Frame{9.0f, 9.0f});
        CHECK(!a.process(0, staleA0, InputId::HostMic, 1, 3, impulse(16), staleOut));
        CHECK(staleOut.front().l == 9.0f && staleOut.back().r == 9.0f);
        const auto freshOut = run(a, 0, freshA0, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(freshOut) == 37);
        const auto lane1Still = run(a, 1, a1, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(lane1Still) == 11);
        const auto bStill = run(b, 0, b0, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(bStill) == 11);
    }

    if (failures) { std::cerr << failures << " check(s) failed\n"; return 1; }
    std::cout << "observed_listener_delay_session_tests: ok\n";
    return 0;
}
