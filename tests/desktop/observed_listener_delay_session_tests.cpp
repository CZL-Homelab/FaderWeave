// SPDX-License-Identifier: AGPL-3.0-only
// Single-TU, synthetic, device-free checks for fw::ObservedListenerDelaySession.
// Compile directly with g++ -std=c++20 -Iapps/native.
#include "audio/observed_listener_delay_session.hpp"
#include "synthetic_listener_lane_scope.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <type_traits>
#include <vector>

// Deterministic allocation-fault seam for the approved-plan assembly boundary.
// Counts only while armed; never affects normal test execution.
static bool allocationFaultArmed = false;
static std::size_t allocationFaultAt = 0;
static std::size_t allocationFaultCount = 0;
static bool allocationFaultNow() {
    if (!allocationFaultArmed) return false;
    if (++allocationFaultCount < allocationFaultAt) return false;
    allocationFaultArmed = false;
    return true;
}
static void armAllocationFault(std::size_t failAt) {
    allocationFaultArmed = true;
    allocationFaultAt = failAt;
    allocationFaultCount = 0;
}
void* operator new(std::size_t size) {
    if (allocationFaultNow()) throw std::bad_alloc{};
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t size) {
    if (allocationFaultNow()) throw std::bad_alloc{};
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc{};
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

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

// Dry node 1 fans out to `joins` processing branches of `proc` frames, so
// each dry edge 1->join needs `proc` frames of compensation.
static LA::Plan fanPlan(unsigned joins, unsigned proc) {
    std::vector<Node> nodes{nd(1, NodeClass::passthrough)};
    std::vector<LA::Edge> edges;
    for (unsigned j = 0; j < joins; ++j) {
        const unsigned src = 2 + j, join = 2 + joins + j;
        nodes.push_back(nd(src, NodeClass::processing, proc));
        nodes.push_back(nd(join, NodeClass::passthrough));
        edges.push_back({1, join});
        edges.push_back({src, join});
    }
    return LA::compute(nodes, edges);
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
static std::vector<Binding> bindJoins(unsigned joins, InputId source) {
    std::vector<Binding> bindings;
    bindings.reserve(joins);
    for (unsigned j = 0; j < joins; ++j)
        bindings.push_back({1, 2 + joins + j, source});
    return bindings;
}
static bool sameFrames(const std::vector<Frame>& a, const std::vector<Frame>& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(),
                      [](Frame x, Frame y) { return x.l == y.l && x.r == y.r; });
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

    // Resource-budget prepare failure and zero-copy zero-delay edges in the
    // real dual-lane observed session. Lane 0's 11-non-zero-edge replacement
    // exceeds the bank budget: the wrapper consumes the version and
    // invalidates Lane 0 (old ticket refused, old pending impulse never
    // leaks), while Lane 1 keeps its exact ticket, epoch and pending tail.
    // After Lane 0 recovers on a newer version and source, Lane 1's legal
    // zero-delay edge is zero-copy in place for its bound source only, and
    // wrong ticket/source, unknown edge and partial overlap publish nothing.
    {
        ObservedListenerDelaySession session;
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::PhoneMic, 1);
        open(matrix, InputId::HostMic, 2);
        open(matrix, InputId::PhoneMic, 2);
        CHECK(session.configure(0, 1, matrix, trusted(1), delayPlan(37),
                                bindBoth(InputId::HostMic)));
        CHECK(session.configure(1, 1, matrix, trusted(2), delayPlan(11),
                                bindBoth(InputId::HostMic)));
        const auto lane0Ticket = session.currentTicket(0);
        const auto lane1Ticket = session.currentTicket(1);
        const auto lane0Epoch = session.epoch(0);
        const auto lane1Epoch = session.epoch(1);
        const unsigned bothBits =
            (1u << static_cast<unsigned>(InputId::HostMic)) |
            (1u << static_cast<unsigned>(InputId::PhoneMic));
        CHECK(session.allowedMask(0) == bothBits);
        CHECK(session.allowedMask(1) == bothBits);

        std::vector<Frame> pending0(20, Frame{0.0f, 0.0f});
        pending0[0] = Frame{1.0f, 0.5f};
        CHECK(session.process(0, lane0Ticket, InputId::HostMic, 1, 3,
                              std::span<const Frame>(pending0.data(), pending0.size()),
                              std::span<Frame>(pending0.data(), pending0.size())));
        CHECK(firstNonzero(pending0) == -1);
        std::vector<Frame> pending1(5, Frame{0.0f, 0.0f});
        pending1[0] = Frame{1.0f, 0.5f};
        CHECK(session.process(1, lane1Ticket, InputId::HostMic, 1, 3,
                              std::span<const Frame>(pending1.data(), pending1.size()),
                              std::span<Frame>(pending1.data(), pending1.size())));
        CHECK(firstNonzero(pending1) == -1);

        const auto overBudget = fanPlan(11, 10);
        CHECK(overBudget.ok());
        CHECK(overBudget.compensations().size() == 11);
        CHECK(!session.configure(0, 2, matrix, trusted(1), overBudget,
                                 bindJoins(11, InputId::HostMic)));
        CHECK(!session.configured(0));
        CHECK(session.epoch(0) == lane0Epoch + 1);
        CHECK(session.highestControlVersion(0) == 2);
        CHECK(session.openMask(0) == 0 && session.allowedMask(0) == 0);
        CHECK(!session.currentTicket(0).valid());
        expectRefused(session, 0, lane0Ticket, InputId::HostMic);
        expectRefused(session, 0, lane0Ticket, InputId::PhoneMic);

        CHECK(session.configured(1));
        CHECK(session.epoch(1) == lane1Epoch);
        CHECK(session.highestControlVersion(1) == 1);
        CHECK(session.currentTicket(1) == lane1Ticket);
        CHECK(session.openMask(1) == bothBits && session.allowedMask(1) == bothBits);

        // Fresh Lane 0 plan/source on a strictly newer version; the old
        // pending impulse (which would surface at frame 17 here) never leaks.
        CHECK(session.configure(0, 3, matrix, trusted(1), delayPlan(37),
                                bindBoth(InputId::PhoneMic)));
        CHECK(session.configured(0));
        const auto recoveredTicket = session.currentTicket(0);
        CHECK(recoveredTicket.valid() && recoveredTicket != lane0Ticket);
        CHECK(session.epoch(0) == lane0Epoch + 2);
        std::vector<Frame> fresh(64, Frame{0.0f, 0.0f});
        fresh[0] = Frame{-0.75f, 0.25f};
        CHECK(session.process(0, recoveredTicket, InputId::PhoneMic, 1, 3,
                              std::span<const Frame>(fresh.data(), fresh.size()),
                              std::span<Frame>(fresh.data(), fresh.size())));
        CHECK(firstNonzero(fresh) == 37);
        CHECK(fresh[37].l == -0.75f && fresh[37].r == 0.25f);
        CHECK(fresh[17].l == 0.0f && fresh[17].r == 0.0f);
        expectRefused(session, 0, lane0Ticket, InputId::PhoneMic);

        // Lane 1 legal zero-delay edge (2->3) is transparent in place for its
        // bound source and does not drain its pending delayed edge (1->3).
        std::vector<Frame> zeroIn = impulse(12);
        const auto zeroSnapshot = zeroIn;
        CHECK(session.process(1, lane1Ticket, InputId::HostMic, 2, 3,
                              std::span<const Frame>(zeroIn.data(), zeroIn.size()),
                              std::span<Frame>(zeroIn.data(), zeroIn.size())));
        CHECK(sameFrames(zeroIn, zeroSnapshot));
        CHECK(session.process(1, lane1Ticket, InputId::HostMic, 2, 3,
                              std::span<const Frame>{}, std::span<Frame>{}));

        // PhoneMic is allowed by Lane 1's observed mask but not bound to
        // either edge; wrong ticket, unknown edge and partial overlap also
        // write nothing.
        std::vector<Frame> refused = zeroSnapshot;
        const auto refuseIn = std::span<const Frame>(refused.data(), refused.size());
        const auto refuseOut = std::span<Frame>(refused.data(), refused.size());
        CHECK(!session.process(1, lane1Ticket, InputId::PhoneMic, 2, 3,
                               refuseIn, refuseOut));
        CHECK(!session.process(1, lane1Ticket, InputId::PhoneMic, 1, 3,
                               refuseIn, refuseOut));
        CHECK(!session.process(1, recoveredTicket, InputId::HostMic, 2, 3,
                               refuseIn, refuseOut));
        CHECK(!session.process(1, lane1Ticket, InputId::HostMic, 1, 9,
                               refuseIn, refuseOut));
        CHECK(sameFrames(refused, zeroSnapshot));

        std::vector<Frame> shared(16, Frame{9.0f, 9.0f});
        shared[0] = Frame{1.0f, 0.0f};
        CHECK(!session.process(1, lane1Ticket, InputId::HostMic, 2, 3,
                               std::span<const Frame>(shared.data(), 8),
                               std::span<Frame>(shared.data() + 4, 8)));
        CHECK(shared[0].l == 1.0f && shared[4].l == 9.0f && shared[11].r == 9.0f);

        // Lane 1's original pending impulse still surfaces exactly at frame 6.
        std::vector<Frame> lane1Tail(64, Frame{0.0f, 0.0f});
        CHECK(session.process(1, lane1Ticket, InputId::HostMic, 1, 3,
                              std::span<const Frame>(lane1Tail.data(), lane1Tail.size()),
                              std::span<Frame>(lane1Tail.data(), lane1Tail.size())));
        CHECK(firstNonzero(lane1Tail) == 6);
        CHECK(lane1Tail[6].l == 1.0f && lane1Tail[6].r == 0.5f);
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

    // Read-only estimate before real observed configure rejection and
    // success: the estimate reports dual-lane resource totals and the
    // blocking lane but consumes no control version or lane state. The real
    // over-budget rejection still consumes version 6 and invalidates lane 0
    // fail-closed; a read-only query for version 7 does not consume it, so
    // the real configure succeeds, and lane 1's old pulse stays normal.
    {
        ObservedListenerDelaySession session;
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        CHECK(session.configure(0, 5, matrix, trusted(1), delayPlan(37),
                                bindBoth(InputId::HostMic)));
        CHECK(session.configure(1, 10, matrix, trusted(2), delayPlan(11),
                                bindBoth(InputId::HostMic)));
        const auto ticket0 = session.currentTicket(0);
        const auto ticket1 = session.currentTicket(1);
        const auto epoch0 = session.epoch(0);
        const auto epoch1 = session.epoch(1);
        CHECK(ticket0.valid() && ticket1.valid());

        std::vector<Frame> pending0(20, Frame{0.0f, 0.0f});
        pending0[0] = Frame{1.0f, 0.5f};
        CHECK(session.process(0, ticket0, InputId::HostMic, 1, 3,
                              std::span<const Frame>(pending0.data(), pending0.size()),
                              std::span<Frame>(pending0.data(), pending0.size())));
        CHECK(firstNonzero(pending0) == -1);
        std::vector<Frame> pending1(5, Frame{0.0f, 0.0f});
        pending1[0] = Frame{0.75f, -0.25f};
        CHECK(session.process(1, ticket1, InputId::HostMic, 1, 3,
                              std::span<const Frame>(pending1.data(), pending1.size()),
                              std::span<Frame>(pending1.data(), pending1.size())));
        CHECK(firstNonzero(pending1) == -1);

        const std::size_t edgeBytes = LatencyCompensator::storageBytes;
        const auto before = session.resourceBudget();
        CHECK(before.totalSteadyBytes == 2 * edgeBytes);
        CHECK(before.lanes[0].steadyBytes == edgeBytes &&
              before.lanes[1].steadyBytes == edgeBytes);
        CHECK(before.metadataBudgetBytes ==
              ListenerDelaySession::metadataBudgetBytes);

        const auto overBudget = fanPlan(11, 10);
        CHECK(overBudget.ok());
        const auto overBindings = bindJoins(11, InputId::HostMic);
        const auto rejectedEstimate = session.estimateConfigure(
            0, 6, matrix, trusted(1), overBudget, overBindings);
        CHECK(!rejectedEstimate.ok() &&
              rejectedEstimate.problem ==
                  ObservedListenerDelaySession::EstimateProblem::laneRejected);
        CHECK(rejectedEstimate.slot == 0 &&
              rejectedEstimate.lane.lane == 0 &&
              rejectedEstimate.lane.problem ==
                  ListenerDelaySession::ConfigureProblem::bankRejected);
        CHECK(rejectedEstimate.lane.bank.problem ==
              LatencyCompensatorBank::FitProblem::nonzeroEdgesExceeded);
        CHECK(rejectedEstimate.lane.totalSteadyBytes == 2 * edgeBytes &&
              rejectedEstimate.lane.laneSteadyBytes == edgeBytes &&
              rejectedEstimate.lane.otherLaneSteadyBytes == edgeBytes);
        CHECK(rejectedEstimate.lane.replacementPeakBytes ==
              13 * edgeBytes +
                  ListenerDelaySession::metadataBudgetBytes);
        // Read-only estimate consumed nothing: the real configure(6) still
        // sees version 6 as new, then consumes it and fails closed.
        CHECK(session.highestControlVersion(0) == 5 &&
              session.configured(0) && session.epoch(0) == epoch0 &&
              session.currentTicket(0) == ticket0);
        CHECK(session.highestControlVersion(1) == 10 &&
              session.configured(1) && session.epoch(1) == epoch1 &&
              session.currentTicket(1) == ticket1);
        CHECK(session.resourceBudget().totalSteadyBytes == 2 * edgeBytes);

        CHECK(!session.configure(0, 6, matrix, trusted(1), overBudget,
                                 overBindings));
        CHECK(!session.configured(0) &&
              session.highestControlVersion(0) == 6 &&
              session.epoch(0) == epoch0 + 1 &&
              !session.currentTicket(0).valid());
        CHECK(session.openMask(0) == 0 && session.allowedMask(0) == 0);
        expectRefused(session, 0, ticket0, InputId::HostMic);
        // The failed real configure invalidated only lane 0; lane 1 keeps
        // its version, ticket and pending pulse history.
        CHECK(session.configured(1) &&
              session.highestControlVersion(1) == 10 &&
              session.epoch(1) == epoch1 &&
              session.currentTicket(1) == ticket1);
        auto lane1Tail = std::vector<Frame>(64, Frame{0.0f, 0.0f});
        std::vector<Frame> lane1TailOut(64, Frame{0.0f, 0.0f});
        CHECK(session.process(1, ticket1, InputId::HostMic, 1, 3,
                              lane1Tail, lane1TailOut));
        CHECK(firstNonzero(lane1TailOut) == 6);
        CHECK(lane1TailOut[6].l == 0.75f && lane1TailOut[6].r == -0.25f);
        CHECK(session.resourceBudget().totalSteadyBytes == 2 * edgeBytes);

        // Read-only valid estimate for version 7 does not consume version 7;
        // the real configure then installs a legal new version on lane 0.
        const auto validPlan = delayPlan(37);
        const auto validBindings = bindBoth(InputId::HostMic);
        const auto validEstimate = session.estimateConfigure(
            0, 7, matrix, trusted(1), validPlan, validBindings);
        CHECK(validEstimate.ok() &&
              validEstimate.problem ==
                  ObservedListenerDelaySession::EstimateProblem::none);
        CHECK(validEstimate.slot == 0 && validEstimate.lane.lane == 0 &&
              validEstimate.lane.problem ==
                  ListenerDelaySession::ConfigureProblem::none);
        CHECK(validEstimate.lane.laneSteadyBytes == edgeBytes &&
              validEstimate.lane.otherLaneSteadyBytes == edgeBytes &&
              validEstimate.lane.totalSteadyBytes == 2 * edgeBytes);
        CHECK(validEstimate.lane.replacementPeakBytes ==
              3 * edgeBytes +
                  ListenerDelaySession::metadataBudgetBytes);
        CHECK(session.highestControlVersion(0) == 6 &&
              !session.configured(0) && session.epoch(0) == epoch0 + 1);
        CHECK(session.highestControlVersion(1) == 10 &&
              session.currentTicket(1) == ticket1);

        CHECK(session.configure(0, 7, matrix, trusted(1), validPlan,
                                validBindings));
        const auto newTicket0 = session.currentTicket(0);
        CHECK(session.configured(0) && newTicket0.valid() &&
              newTicket0 != ticket0 && session.epoch(0) == epoch0 + 2);
        CHECK(session.highestControlVersion(0) == 7);
        CHECK(session.configured(1) &&
              session.highestControlVersion(1) == 10 &&
              session.epoch(1) == epoch1 &&
              session.currentTicket(1) == ticket1);
        CHECK(session.resourceBudget().totalSteadyBytes == 2 * edgeBytes);

        const auto lane0Fresh = run(session, 0, newTicket0,
                                    InputId::HostMic, impulse(64));
        CHECK(firstNonzero(lane0Fresh) == 37);
        const auto lane1Fresh = run(session, 1, ticket1,
                                    InputId::HostMic, impulse(64));
        CHECK(firstNonzero(lane1Fresh) == 11);
        expectRefused(session, 0, ticket0, InputId::HostMic);
        const auto staleEstimate = session.estimateConfigure(
            0, 7, matrix, trusted(1), validPlan, validBindings);
        CHECK(staleEstimate.problem ==
              ObservedListenerDelaySession::EstimateProblem::staleControlVersion);
        CHECK(session.configured(0) && session.currentTicket(0) == newTicket0 &&
              session.epoch(0) == epoch0 + 2);
    }

    // Test-only narrow seam adapter: two trusted ListenerClock owners start
    // at the same generation count and drive the two observed lanes of one
    // dual-listener observed session. Legal listener roles/edges process
    // normally; a foreign clock owner with the same generation, a foreign
    // session owner/lane ticket, or a cross-lane ticket is refused without
    // publishing output or polluting either lane's pending history or the
    // peer's tickets. Resetting one scope advances only its clock/lane
    // generation pair; its old paired tickets fail closed while the peer
    // keeps its own ticket and pending history.
    {
        using Scope = synthetic_rnd::SyntheticListenerLaneScope;
        static_assert(!std::is_copy_constructible_v<Scope>);
        static_assert(!std::is_move_constructible_v<Scope>);
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        ObservedListenerDelaySession dual;
        Scope l1(1, dual, 0);
        Scope l2(2, dual, 1);
        CHECK(l1.beginClock() && l2.beginClock());
        const auto clock1 = l1.clockTicket();
        const auto clock2 = l2.clockTicket();
        CHECK(clock1.valid() && clock2.valid());
        CHECK(clock1.generation == 1 && clock2.generation == 1);
        CHECK(clock1.owner != 0 && clock2.owner != 0 &&
              clock1.owner != clock2.owner);
        CHECK(clock1 != clock2);
        CHECK(l1.listener() == 1 && l2.listener() == 2);
        CHECK(!l1.acceptFrames(clock2, 0, 4, 31)); // Foreign clock owner.
        CHECK(l1.acceptFrames(clock1, 0, 4, 31));
        CHECK(l1.acceptFrames(clock1, 4, 3, 31));
        CHECK(!l1.acceptFrames(clock1, 8, 2, 31)); // Gap refused.
        CHECK(l1.acceptFrames(clock1, 7, 2, 7));
        CHECK(l2.acceptFrames(clock2, 0, 5, 31));

        CHECK(l1.configure(1, matrix, delayPlan(37),
                           bindBoth(InputId::HostMic)));
        CHECK(l2.configure(1, matrix, delayPlan(11),
                           bindBoth(InputId::HostMic)));
        const auto lane1 = l1.laneTicket();
        const auto lane2 = l2.laneTicket();
        CHECK(lane1.valid() && lane2.valid());
        CHECK(lane1.epoch == 1 && lane2.epoch == 1);
        CHECK(lane1.lane == 0 && lane2.lane == 1);
        CHECK(lane1.owner == lane2.owner); // Same session, distinct lanes.
        CHECK(dual.epoch(0) == 1 && dual.epoch(1) == 1);

        // Stage independent pending pulses in both lanes through the scope.
        std::vector<Frame> pending1(10, Frame{0.0f, 0.0f});
        pending1[0] = Frame{1.0f, 0.5f};
        CHECK(l1.process(clock1, lane1, InputId::HostMic, 1, 3,
                         std::span<const Frame>(pending1.data(), pending1.size()),
                         std::span<Frame>(pending1.data(), pending1.size())));
        std::vector<Frame> pending2(5, Frame{0.0f, 0.0f});
        pending2[0] = Frame{-0.75f, 0.25f};
        CHECK(l2.process(clock2, lane2, InputId::HostMic, 1, 3,
                         std::span<const Frame>(pending2.data(), pending2.size()),
                         std::span<Frame>(pending2.data(), pending2.size())));
        CHECK(firstNonzero(pending1) == -1 && firstNonzero(pending2) == -1);

        // Independent second session/clock owner, also generation 1.
        ObservedListenerDelaySession foreign;
        Scope foreignScope(1, foreign, 0);
        CHECK(foreignScope.beginClock());
        CHECK(foreignScope.configure(1, matrix, delayPlan(5),
                                     bindBoth(InputId::HostMic)));
        const auto foreignClock = foreignScope.clockTicket();
        const auto foreignLane = foreignScope.laneTicket();
        CHECK(foreignClock.valid() && foreignLane.valid());
        CHECK(foreignClock.generation == 1 && foreignLane.epoch == 1);
        CHECK(foreignClock.owner != clock1.owner &&
              foreignClock.owner != clock2.owner);
        CHECK(foreignLane.owner != lane1.owner &&
              foreignLane.owner != lane2.owner);

        // Wrong clock owner (same generation), foreign session/lane ticket
        // and cross-lane tickets all fail closed with untouched output and
        // no history drained from either lane.
        std::vector<Frame> refused(16, Frame{9.0f, 9.0f});
        CHECK(!l1.process(clock2, lane1, InputId::HostMic, 1, 3,
                          impulse(16), refused));
        CHECK(!l1.process(foreignClock, lane1, InputId::HostMic, 1, 3,
                          impulse(16), refused));
        CHECK(!l1.process(clock1, lane2, InputId::HostMic, 1, 3,
                          impulse(16), refused));
        CHECK(!l1.process(clock1, foreignLane, InputId::HostMic, 1, 3,
                          impulse(16), refused));
        CHECK(!l1.process(foreignClock, foreignLane, InputId::HostMic, 1, 3,
                          impulse(16), refused));
        CHECK(!l2.process(clock1, lane2, InputId::HostMic, 1, 3,
                          impulse(16), refused));
        CHECK(!l2.process(clock2, lane1, InputId::HostMic, 1, 3,
                          impulse(16), refused));
        CHECK(!l2.process(foreignClock, foreignLane, InputId::HostMic, 1, 3,
                          impulse(16), refused));
        CHECK(refused.front().l == 9.0f && refused.back().r == 9.0f);

        // Own paired tickets work and expose exactly the pending tails.
        auto tail1 = std::vector<Frame>(40, Frame{0.0f, 0.0f});
        std::vector<Frame> tail1Out(40, Frame{0.0f, 0.0f});
        CHECK(l1.process(clock1, lane1, InputId::HostMic, 1, 3,
                         tail1, tail1Out));
        CHECK(firstNonzero(tail1Out) == 27);
        CHECK(tail1Out[27].l == 1.0f && tail1Out[27].r == 0.5f);
        auto tail2 = std::vector<Frame>(64, Frame{0.0f, 0.0f});
        std::vector<Frame> tail2Out(64, Frame{0.0f, 0.0f});
        CHECK(l2.process(clock2, lane2, InputId::HostMic, 1, 3,
                         tail2, tail2Out));
        CHECK(firstNonzero(tail2Out) == 6);
        CHECK(tail2Out[6].l == -0.75f && tail2Out[6].r == 0.25f);

        // Stage fresh pending history, then reset only scope 1's paired
        // generation. Its old clock/lane pair is refused and its old tail
        // is gone; scope 2 keeps its exact ticket and pending history.
        std::vector<Frame> again1(5, Frame{0.0f, 0.0f});
        again1[0] = Frame{0.5f, -0.5f};
        CHECK(l1.process(clock1, lane1, InputId::HostMic, 1, 3,
                         std::span<const Frame>(again1.data(), again1.size()),
                         std::span<Frame>(again1.data(), again1.size())));
        std::vector<Frame> again2(5, Frame{0.0f, 0.0f});
        again2[0] = Frame{-0.75f, 0.25f};
        CHECK(l2.process(clock2, lane2, InputId::HostMic, 1, 3,
                         std::span<const Frame>(again2.data(), again2.size()),
                         std::span<Frame>(again2.data(), again2.size())));
        const auto lane1EpochBefore = dual.epoch(0);
        const auto lane2EpochBefore = dual.epoch(1);
        CHECK(l1.beginClock());
        const auto clock1b = l1.clockTicket();
        const auto lane1b = l1.laneTicket();
        CHECK(clock1b.valid() && lane1b.valid());
        CHECK(clock1b.generation == clock1.generation + 1);
        CHECK(lane1b.epoch == lane1EpochBefore + 1);
        CHECK(dual.epoch(1) == lane2EpochBefore);
        CHECK(dual.currentTicket(1) == lane2);
        refused = std::vector<Frame>(16, Frame{9.0f, 9.0f});
        CHECK(!l1.process(clock1, lane1, InputId::HostMic, 1, 3,
                          impulse(16), refused));
        CHECK(!l1.process(clock1b, lane1, InputId::HostMic, 1, 3,
                          impulse(16), refused));
        CHECK(!l1.process(clock1, lane1b, InputId::HostMic, 1, 3,
                          impulse(16), refused));
        CHECK(refused.front().l == 9.0f && refused.back().r == 9.0f);
        const auto fresh = run(dual, 0, lane1b, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(fresh) == 37);
        auto peerTail = std::vector<Frame>(64, Frame{0.0f, 0.0f});
        std::vector<Frame> peerTailOut(64, Frame{0.0f, 0.0f});
        CHECK(l2.process(clock2, lane2, InputId::HostMic, 1, 3,
                         peerTail, peerTailOut));
        CHECK(firstNonzero(peerTailOut) == 6);
    }

    // End-to-end synthetic failure-close boundary in the observed dual-lane
    // session: a delayed-edge call whose input/output spans partially overlap
    // is refused mid-stream without publishing, draining or advancing either
    // lane's pending history. The following segmented blocks still emit the
    // original lane-0 and peer lane-1 pulses at their exact frame positions,
    // and the same-lane zero-delay alias path is unaffected (no extra write
    // or history drain).
    {
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        ObservedListenerDelaySession session;
        CHECK(session.configure(0, 1, matrix, trusted(1), delayPlan(37),
                                bindBoth(InputId::HostMic)));
        CHECK(session.configure(1, 1, matrix, trusted(2), delayPlan(11),
                                bindBoth(InputId::HostMic)));
        const auto lane0Ticket = session.currentTicket(0);
        const auto lane1Ticket = session.currentTicket(1);
        const auto lane0Epoch = session.epoch(0);
        const auto lane1Epoch = session.epoch(1);

        // Two segmented blocks establish pending history on both lanes: a
        // lane-0 impulse at global frame 2 (37-frame delay) and a lane-1
        // impulse at global frame 0 (11-frame delay).
        auto first0a = std::vector<Frame>(2, Frame{0.0f, 0.0f});
        auto first0aOut = std::vector<Frame>(2, Frame{0.0f, 0.0f});
        CHECK(session.process(0, lane0Ticket, InputId::HostMic, 1, 3,
                              first0a, first0aOut));
        std::vector<Frame> first0b(18, Frame{0.0f, 0.0f});
        first0b[0] = Frame{1.0f, 0.5f};
        CHECK(session.process(0, lane0Ticket, InputId::HostMic, 1, 3,
                              std::span<const Frame>(first0b.data(), first0b.size()),
                              std::span<Frame>(first0b.data(), first0b.size())));
        CHECK(firstNonzero(first0b) == -1);
        std::vector<Frame> first1(5, Frame{0.0f, 0.0f});
        first1[0] = Frame{-0.75f, 0.25f};
        CHECK(session.process(1, lane1Ticket, InputId::HostMic, 1, 3,
                              std::span<const Frame>(first1.data(), first1.size()),
                              std::span<Frame>(first1.data(), first1.size())));
        CHECK(firstNonzero(first1) == -1);

        // Refused delayed-edge partial overlap on lane 0: 8-frame input at
        // offset 0 and 8-frame output at offset 4 overlap. Output storage is
        // bit-for-bit untouched and no lane state changes.
        std::vector<Frame> shared(16, Frame{9.0f, 9.0f});
        shared[0] = Frame{0.25f, -0.5f};
        shared[7] = Frame{0.75f, 0.25f};
        const auto sharedBefore = shared;
        CHECK(!session.process(0, lane0Ticket, InputId::HostMic, 1, 3,
                               std::span<const Frame>(shared.data(), 8),
                               std::span<Frame>(shared.data() + 4, 8)));
        CHECK(sameFrames(shared, sharedBefore));
        CHECK(session.epoch(0) == lane0Epoch &&
              session.epoch(1) == lane1Epoch);
        CHECK(session.currentTicket(0) == lane0Ticket &&
              session.currentTicket(1) == lane1Ticket);

        // A wrong-owner refusal on the same delayed edge also publishes
        // nothing and leaves both histories intact.
        ObservedListenerDelaySession other;
        CHECK(other.configure(0, 1, matrix, trusted(1), delayPlan(19),
                              bindBoth(InputId::HostMic)));
        const auto otherTicket = other.currentTicket(0);
        auto refused = std::vector<Frame>(8, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, otherTicket, InputId::HostMic, 1, 3,
                               impulse(8), refused));
        CHECK(refused.front().l == 9.0f && refused.back().r == 9.0f);

        // Continue lane 0 in segmented blocks: the pending impulse at global
        // frame 2 emerges at global 39, i.e. 19 frames into a block that
        // starts at global 20. The refused partial overlap did not consume
        // or advance the delay line, and lane 1's pending tail still surfaces
        // at local frame 6.
        const auto tail0 = run(session, 0, lane0Ticket, InputId::HostMic,
                               std::vector<Frame>(40, Frame{0.0f, 0.0f}));
        CHECK(firstNonzero(tail0) == 19);
        CHECK(tail0[19].l == 1.0f && tail0[19].r == 0.5f);
        const auto tail1 = run(session, 1, lane1Ticket, InputId::HostMic,
                               std::vector<Frame>(64, Frame{0.0f, 0.0f}));
        CHECK(firstNonzero(tail1) == 6);
        CHECK(tail1[6].l == -0.75f && tail1[6].r == 0.25f);
        CHECK(session.epoch(0) == lane0Epoch &&
              session.epoch(1) == lane1Epoch);
    }


    // Approved-plan receipts: two lanes in one observed session share the
    // same numeric clock generation, lane epoch and legal edge set, but each
    // accepted plan snapshot owns a distinct receipt. Compensation and
    // processing derive only from that lane's approved plan; a tampered or
    // cross-lane receipt, an illegal edge or a changed plan snapshot fails
    // closed without publishing or consuming peer history.
    {
        using Scope = synthetic_rnd::SyntheticListenerLaneScope;
        const auto dualJoin = [](unsigned first, unsigned second) {
            return LA::compute(
                {nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, first),
                 nd(3, NodeClass::passthrough), nd(4, NodeClass::processing, second),
                 nd(5, NodeClass::passthrough)},
                {{1, 3}, {2, 3}, {1, 5}, {4, 5}});
        };
        const auto bindDual = [](InputId source) {
            return std::vector<Binding>{
                {1, 3, source}, {2, 3, source}, {1, 5, source}, {4, 5, source}};
        };
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        ObservedListenerDelaySession dual;
        Scope l1(1, dual, 0), l2(2, dual, 1);
        CHECK(l1.beginClock() && l2.beginClock());
        CHECK(l1.clockTicket().generation == 1 &&
              l2.clockTicket().generation == 1);
        const auto plan0 = dualJoin(37, 11);
        const auto plan1 = dualJoin(11, 5);
        CHECK(plan0.ok() && plan1.ok());
        CHECK(l1.configureApproved(6, matrix, plan0, bindDual(InputId::HostMic)));
        CHECK(l2.configureApproved(4, matrix, plan1, bindDual(InputId::HostMic)));
        const auto receipt0 = l1.planReceipt();
        const auto receipt1 = l2.planReceipt();
        CHECK(receipt0.valid() && receipt1.valid());
        CHECK(receipt0.planOwner != 0 && receipt1.planOwner != 0 &&
              receipt0.planOwner != receipt1.planOwner);
        CHECK(receipt0.clock.generation == 1 &&
              receipt1.clock.generation == 1);
        CHECK(receipt0.lane.epoch == 1 && receipt1.lane.epoch == 1);
        CHECK(receipt0.lane.lane == 0 && receipt1.lane.lane == 1);
        CHECK(receipt0.listener == 1 && receipt1.listener == 2);

        unsigned frames = 999;
        CHECK(l1.compensation(receipt0, 1, 3, frames) && frames == 37);
        CHECK(l1.compensation(receipt0, 1, 5, frames) && frames == 11);
        CHECK(l1.compensation(receipt0, 2, 3, frames) && frames == 0); // Legal zero.
        CHECK(l1.compensation(receipt0, 4, 5, frames) && frames == 0);
        CHECK(!l1.compensation(receipt0, 3, 5, frames)); // Unknown edge.
        CHECK(l2.compensation(receipt1, 1, 3, frames) && frames == 11);
        CHECK(l2.compensation(receipt1, 1, 5, frames) && frames == 5);
        // Cross-lane plan receipts are refused even with equal legal edges.
        CHECK(!l1.compensation(receipt1, 1, 3, frames));
        CHECK(!l2.compensation(receipt0, 1, 3, frames));
        // Caller-tampered receipt fields are refused without touching state.
        auto tampered = receipt0;
        tampered.planOwner = receipt1.planOwner;
        CHECK(!l1.compensation(tampered, 1, 3, frames));
        auto tamperedOut = std::vector<Frame>(8, Frame{9.0f, 9.0f});
        CHECK(!l1.processPlanned(tampered, InputId::HostMic, 1, 3,
                                 impulse(8), tamperedOut));
        CHECK(tamperedOut.front().l == 9.0f && tamperedOut.back().r == 9.0f);
        tampered = receipt0;
        tampered.lane.epoch = 2;
        CHECK(!l1.compensation(tampered, 1, 3, frames));
        tampered = receipt0;
        tampered.listener = 2;
        CHECK(!l1.compensation(tampered, 1, 3, frames));

        // Stage independent pending pulses on both lanes through plan
        // receipts, then verify refused cross-lane/illegal calls did not
        // drain either lane's history.
        std::vector<Frame> pending0(10, Frame{0.0f, 0.0f});
        pending0[0] = Frame{1.0f, 0.5f};
        CHECK(l1.processPlanned(receipt0, InputId::HostMic, 1, 3,
                                pending0, pending0));
        CHECK(firstNonzero(pending0) == -1);
        std::vector<Frame> pending1(2, Frame{0.0f, 0.0f});
        pending1[0] = Frame{-0.75f, 0.25f};
        CHECK(l2.processPlanned(receipt1, InputId::HostMic, 1, 5,
                                pending1, pending1));
        CHECK(firstNonzero(pending1) == -1);

        std::vector<Frame> refused(8, Frame{9.0f, 9.0f});
        CHECK(!l1.processPlanned(receipt1, InputId::HostMic, 1, 3,
                                 impulse(8), refused));
        CHECK(!l1.processPlanned(receipt0, InputId::HostMic, 3, 5,
                                 impulse(8), refused));
        CHECK(!l1.processPlanned(receipt0, InputId::HostMic, 2, 3,
                                 std::span<const Frame>(refused.data(), 4),
                                 std::span<Frame>(refused.data() + 2, 4))); // Overlap.
        CHECK(refused.front().l == 9.0f && refused.back().r == 9.0f);

        // Legal zero edge through the receipt is transparent; pending delayed
        // history on edge 1->3 still emerges at exact frame 27 (37 - 10).
        auto zero = impulse(6);
        std::vector<Frame> zeroOut(6, Frame{0.0f, 0.0f});
        CHECK(l1.processPlanned(receipt0, InputId::HostMic, 2, 3, zero, zeroOut));
        CHECK(sameFrames(zeroOut, zero));
        auto tail0 = std::vector<Frame>(40, Frame{0.0f, 0.0f});
        std::vector<Frame> tail0Out(40, Frame{0.0f, 0.0f});
        CHECK(l1.processPlanned(receipt0, InputId::HostMic, 1, 3, tail0, tail0Out));
        CHECK(firstNonzero(tail0Out) == 27);
        CHECK(tail0Out[27].l == 1.0f && tail0Out[27].r == 0.5f);
        auto tail1 = std::vector<Frame>(16, Frame{0.0f, 0.0f});
        std::vector<Frame> tail1Out(16, Frame{0.0f, 0.0f});
        CHECK(l2.processPlanned(receipt1, InputId::HostMic, 1, 5, tail1, tail1Out));
        CHECK(firstNonzero(tail1Out) == 3); // 5 - 2 pending frames.
        CHECK(tail1Out[3].l == -0.75f && tail1Out[3].r == 0.25f);

        // Stage fresh peer history, replace only lane 0 with a new approved
        // plan snapshot: the old receipt is refused and its old tail never
        // leaks, while lane 1's receipt, epoch and pending history survive.
        std::vector<Frame> peerPending(4, Frame{0.0f, 0.0f});
        peerPending[0] = Frame{0.75f, -0.25f};
        CHECK(l2.processPlanned(receipt1, InputId::HostMic, 1, 5,
                                peerPending, peerPending));
        const auto replacement = dualJoin(23, 7);
        CHECK(l1.configureApproved(7, matrix, replacement,
                                   bindDual(InputId::HostMic)));
        const auto receipt0b = l1.planReceipt();
        CHECK(receipt0b.valid() && receipt0b.clock == receipt0.clock &&
              receipt0b.lane.lane == receipt0.lane.lane &&
              receipt0b.planOwner != receipt0.planOwner);
        CHECK(!l1.compensation(receipt0, 23, 7, frames));
        CHECK(l1.compensation(receipt0b, 1, 3, frames) && frames == 23);
        CHECK(l1.compensation(receipt0b, 1, 5, frames) && frames == 7);
        std::vector<Frame> oldRefused(8, Frame{9.0f, 9.0f});
        CHECK(!l1.processPlanned(receipt0, InputId::HostMic, 1, 3,
                                 impulse(8), oldRefused));
        CHECK(oldRefused.front().l == 9.0f && oldRefused.back().r == 9.0f);
        auto fresh = run(dual, 0, receipt0b.lane, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(fresh) == 23); // New plan proves no old history remains.
        auto peerTail = std::vector<Frame>(32, Frame{0.0f, 0.0f});
        std::vector<Frame> peerTailOut(32, Frame{0.0f, 0.0f});
        CHECK(l2.processPlanned(receipt1, InputId::HostMic, 1, 5,
                                peerTail, peerTailOut));
        CHECK(firstNonzero(peerTailOut) == 1); // 5 - 4 pending frames.
        CHECK(peerTailOut[1].l == 0.75f && peerTailOut[1].r == -0.25f);
    }

    // Approved-plan failure is a real new command: an invalid or moved-from
    // plan consumes the control version and fails the target lane closed,
    // clearing its receipt and pending history while the peer lane's
    // receipt, ticket and pending history stay untouched. Recovery requires
    // a strictly newer version and a fresh approved plan snapshot.
    {
        using Scope = synthetic_rnd::SyntheticListenerLaneScope;
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        ObservedListenerDelaySession dual;
        Scope l1(1, dual, 0), l2(2, dual, 1);
        CHECK(l1.beginClock() && l2.beginClock());
        const auto plan = delayPlan(37);
        const auto bind = bindBoth(InputId::HostMic);
        CHECK(l1.configureApproved(1, matrix, plan, bind));
        CHECK(l2.configureApproved(1, matrix, delayPlan(11), bind));
        const auto oldReceipt = l1.planReceipt();
        const auto peerReceipt = l2.planReceipt();
        const auto peerTicket = l2.laneTicket();
        const auto peerEpoch = dual.epoch(1);
        CHECK(oldReceipt.valid() && peerReceipt.valid());

        std::vector<Frame> pending0(20, Frame{0.0f, 0.0f});
        pending0[0] = Frame{1.0f, 0.5f};
        CHECK(l1.processPlanned(oldReceipt, InputId::HostMic, 1, 3,
                                std::span<const Frame>(pending0.data(), pending0.size()),
                                std::span<Frame>(pending0.data(), pending0.size())));
        CHECK(firstNonzero(pending0) == -1);
        std::vector<Frame> pending1(5, Frame{0.0f, 0.0f});
        pending1[0] = Frame{-0.75f, 0.25f};
        CHECK(l2.processPlanned(peerReceipt, InputId::HostMic, 1, 3,
                                std::span<const Frame>(pending1.data(), pending1.size()),
                                std::span<Frame>(pending1.data(), pending1.size())));
        CHECK(firstNonzero(pending1) == -1);

        auto movedSource = delayPlan(19);
        LA::Plan movedDestination(std::move(movedSource));
        CHECK(!movedSource.ok());
        CHECK(!l1.configureApproved(2, matrix, movedSource, bind));
        CHECK(!dual.configured(0));
        CHECK(dual.highestControlVersion(0) == 2);
        CHECK(!l1.planReceipt().valid() && !l1.hasLaneTicket());
        unsigned frames = 999;
        CHECK(!l1.compensation(oldReceipt, 1, 3, frames));
        std::vector<Frame> untouched(16, Frame{9.0f, 9.0f});
        CHECK(!l1.processPlanned(oldReceipt, InputId::HostMic, 1, 3,
                                 impulse(16), untouched));
        CHECK(untouched.front().l == 9.0f && untouched.back().r == 9.0f);

        // Peer lane keeps its exact ticket, epoch, receipt and pending tail.
        CHECK(l2.planReceipt() == peerReceipt);
        CHECK(dual.configured(1) && dual.currentTicket(1) == peerTicket &&
              dual.epoch(1) == peerEpoch);
        std::vector<Frame> tail1(64, Frame{0.0f, 0.0f});
        std::vector<Frame> tail1Out(64, Frame{0.0f, 0.0f});
        CHECK(l2.processPlanned(peerReceipt, InputId::HostMic, 1, 3,
                                tail1, tail1Out));
        CHECK(firstNonzero(tail1Out) == 6);
        CHECK(tail1Out[6].l == -0.75f && tail1Out[6].r == 0.25f);

        // Consumed version 2 cannot be replayed; version 3 installs a fresh
        // plan, refuses the old receipt and leaks no old 37-frame tail.
        CHECK(!l1.configureApproved(2, matrix, delayPlan(37), bind));
        CHECK(!dual.configured(0));
        CHECK(l1.configureApproved(3, matrix, delayPlan(23), bind));
        const auto newReceipt = l1.planReceipt();
        CHECK(newReceipt.valid() && newReceipt.planOwner != oldReceipt.planOwner);
        CHECK(l1.compensation(newReceipt, 1, 3, frames) && frames == 23);
        CHECK(!l1.compensation(oldReceipt, 1, 3, frames));
        auto fresh = run(dual, 0, newReceipt.lane, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(fresh) == 23);
        CHECK(fresh[17].l == 0.0f && fresh[17].r == 0.0f);
        CHECK(l2.planReceipt() == peerReceipt);
    }

    // Explicit failure codes for unsupported graph, unsupported plan clock,
    // unsupported observed provenance/device shape and compensation budget.
    // The read-only estimate reports the blocking code without mutating
    // state; the real observed configure consumes the new version and fails
    // closed only the target lane. No real device or device authorization
    // exists in this R&D path: untrusted config or wrong Matrix shape is the
    // fail-closed provenance refusal, never a fake authorization.
    {
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        ObservedListenerDelaySession session;
        CHECK(session.configure(0, 1, matrix, trusted(1), delayPlan(37),
                                bindBoth(InputId::HostMic)));
        CHECK(session.configure(1, 1, matrix, trusted(2), delayPlan(11),
                                bindBoth(InputId::HostMic)));
        const auto peerTicket = session.currentTicket(1);
        const auto peerEpoch = session.epoch(1);
        CHECK(peerTicket.valid());
        std::vector<Frame> peerPending(5, Frame{0.0f, 0.0f});
        peerPending[0] = Frame{-0.75f, 0.25f};
        CHECK(session.process(1, peerTicket, InputId::HostMic, 1, 3,
                              std::span<const Frame>(peerPending.data(), peerPending.size()),
                              std::span<Frame>(peerPending.data(), peerPending.size())));
        CHECK(firstNonzero(peerPending) == -1);

        const auto reactivate = [&](unsigned version) {
            CHECK(session.configure(0, version, matrix, trusted(1), delayPlan(37),
                                    bindBoth(InputId::HostMic)));
            CHECK(session.configured(0));
            return session.currentTicket(0);
        };

        // Unsupported graph (cycle) -> invalidPlan, graph's own reason kept.
        {
            const auto cycle = LA::compute(
                {nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)},
                {{1, 2}, {2, 1}});
            CHECK(!cycle.ok() && cycle.problem() == LA::Problem::cycle);
            const auto old0 = reactivate(2);
            const auto epoch0 = session.epoch(0);
            const auto estimate = session.estimateConfigure(
                0, 3, matrix, trusted(1), cycle, bindBoth(InputId::HostMic));
            CHECK(!estimate.ok() &&
                  estimate.problem ==
                      ObservedListenerDelaySession::EstimateProblem::laneRejected &&
                  estimate.lane.problem ==
                      ListenerDelaySession::ConfigureProblem::invalidPlan &&
                  estimate.lane.bank.problem ==
                      LatencyCompensatorBank::FitProblem::invalidPlan);
            CHECK(session.configured(0) && session.currentTicket(0) == old0 &&
                  session.epoch(0) == epoch0 && session.highestControlVersion(0) == 2);
            CHECK(!session.configure(0, 3, matrix, trusted(1), cycle,
                                     bindBoth(InputId::HostMic)));
            CHECK(!session.configured(0) &&
                  session.highestControlVersion(0) == 3 &&
                  session.epoch(0) == epoch0 + 1);
            expectRefused(session, 0, old0, InputId::HostMic);
        }

        // Unsupported clock (mixed domains) -> distinct unsupportedClock code.
        {
            const auto mismatch = LA::compute(
                {LA::Node{1, NodeClass::passthrough, LA::Clock{48000, 1}, 0, 0, false},
                 LA::Node{2, NodeClass::passthrough, LA::Clock{44100, 1}, 0, 0, false}},
                {{1, 2}});
            CHECK(!mismatch.ok() &&
                  mismatch.problem() == LA::Problem::clockMismatch);
            const auto old0 = reactivate(4);
            const auto epoch0 = session.epoch(0);
            const auto estimate = session.estimateConfigure(
                0, 5, matrix, trusted(1), mismatch, bindBoth(InputId::HostMic));
            CHECK(!estimate.ok() &&
                  estimate.problem ==
                      ObservedListenerDelaySession::EstimateProblem::laneRejected &&
                  estimate.lane.problem ==
                      ListenerDelaySession::ConfigureProblem::unsupportedClock);
            CHECK(session.configured(0) && session.currentTicket(0) == old0 &&
                  session.epoch(0) == epoch0 && session.highestControlVersion(0) == 4);
            CHECK(!session.configure(0, 5, matrix, trusted(1), mismatch,
                                     bindBoth(InputId::HostMic)));
            CHECK(!session.configured(0) &&
                  session.highestControlVersion(0) == 5 &&
                  session.epoch(0) == epoch0 + 1);
            expectRefused(session, 0, old0, InputId::HostMic);
        }

        // Unsupported observed provenance/device: untrusted config and wrong
        // Matrix shape both fail closed as observedMaskRefused, with the
        // inner lane reason invalidConfigMask.
        {
            const auto old0 = reactivate(6);
            const auto epoch0 = session.epoch(0);
            const auto untrusted = session.estimateConfigure(
                0, 7, matrix, ListenerConfig{1, false, true}, delayPlan(37),
                bindBoth(InputId::HostMic));
            CHECK(!untrusted.ok() &&
                  untrusted.problem ==
                      ObservedListenerDelaySession::EstimateProblem::observedMaskRefused &&
                  untrusted.lane.problem ==
                      ListenerDelaySession::ConfigureProblem::invalidConfigMask);
            Matrix wrongShape = matrix;
            wrongShape.inputs = 4;
            const auto badShape = session.estimateConfigure(
                0, 7, wrongShape, trusted(1), delayPlan(37),
                bindBoth(InputId::HostMic));
            CHECK(!badShape.ok() &&
                  badShape.problem ==
                      ObservedListenerDelaySession::EstimateProblem::observedMaskRefused &&
                  badShape.lane.problem ==
                      ListenerDelaySession::ConfigureProblem::invalidBindings);
            CHECK(session.configured(0) && session.currentTicket(0) == old0 &&
                  session.highestControlVersion(0) == 6);
            CHECK(!session.configure(0, 7, matrix, ListenerConfig{1, false, true},
                                     delayPlan(37), bindBoth(InputId::HostMic)));
            CHECK(!session.configured(0) &&
                  session.highestControlVersion(0) == 7 &&
                  session.epoch(0) == epoch0 + 1);
            expectRefused(session, 0, old0, InputId::HostMic);
        }

        // Compensation budget exceeded -> bankRejected + structured reason.
        {
            const auto overBudget = fanPlan(11, 10);
            CHECK(overBudget.ok() && overBudget.compensations().size() == 11);
            const auto old0 = reactivate(8);
            const auto epoch0 = session.epoch(0);
            const auto estimate = session.estimateConfigure(
                0, 9, matrix, trusted(1), overBudget,
                bindJoins(11, InputId::HostMic));
            CHECK(!estimate.ok() &&
                  estimate.problem ==
                      ObservedListenerDelaySession::EstimateProblem::laneRejected &&
                  estimate.lane.problem ==
                      ListenerDelaySession::ConfigureProblem::bankRejected &&
                  estimate.lane.bank.problem ==
                      LatencyCompensatorBank::FitProblem::nonzeroEdgesExceeded);
            CHECK(session.configured(0) && session.currentTicket(0) == old0 &&
                  session.epoch(0) == epoch0 && session.highestControlVersion(0) == 8);
            CHECK(!session.configure(0, 9, matrix, trusted(1), overBudget,
                                     bindJoins(11, InputId::HostMic)));
            CHECK(!session.configured(0) &&
                  session.highestControlVersion(0) == 9 &&
                  session.epoch(0) == epoch0 + 1);
            expectRefused(session, 0, old0, InputId::HostMic);
        }

        // Every rejection left the peer lane's control, ticket, epoch and
        // pending history responsible and intact.
        CHECK(session.configured(1) && session.currentTicket(1) == peerTicket &&
              session.epoch(1) == peerEpoch &&
              session.highestControlVersion(1) == 1);
        auto peerTail = std::vector<Frame>(64, Frame{0.0f, 0.0f});
        std::vector<Frame> peerTailOut(64, Frame{0.0f, 0.0f});
        CHECK(session.process(1, peerTicket, InputId::HostMic, 1, 3,
                              peerTail, peerTailOut));
        CHECK(firstNonzero(peerTailOut) == 6);
        CHECK(peerTailOut[6].l == -0.75f && peerTailOut[6].r == 0.25f);
    }

    // Approved config request -> estimate -> apply/rollback boundary: a
    // fallible snapshot-copy failure (before estimate) and a bank assembly
    // failure (after the read-only estimate succeeds) both return false,
    // consume the target control version, invalidate only the target R&D
    // receipt and leave the original native Matrix and the peer lane's valid
    // snapshot/ticket/pending history untouched. Recovery requires a strictly
    // newer version; the old target receipt stays refused.
    {
        using Scope = synthetic_rnd::SyntheticListenerLaneScope;
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        ObservedListenerDelaySession dual;
        Scope target(1, dual, 0), peer(2, dual, 1);
        CHECK(target.beginClock() && peer.beginClock());
        const auto bind = bindBoth(InputId::HostMic);
        CHECK(target.configureApproved(1, matrix, delayPlan(37), bind));
        CHECK(peer.configureApproved(1, matrix, delayPlan(11), bind));
        const auto targetReceipt = target.planReceipt();
        const auto peerReceipt = peer.planReceipt();
        const auto peerTicket = peer.laneTicket();
        const auto peerEpoch = dual.epoch(1);
        CHECK(targetReceipt.valid() && peerReceipt.valid() && peerTicket.valid());

        // Peer pending pulse at local frame 6 after its 5-frame stage.
        std::vector<Frame> peerStage(5, Frame{0.0f, 0.0f});
        peerStage[0] = Frame{0.75f, -0.25f};
        CHECK(peer.processPlanned(peerReceipt, InputId::HostMic, 1, 3,
                                  std::span<const Frame>(peerStage.data(), peerStage.size()),
                                  std::span<Frame>(peerStage.data(), peerStage.size())));
        CHECK(firstNonzero(peerStage) == -1);

        Matrix native = matrix;
        auto nativeBank = std::make_unique<SyncBank>();
        native.alignment[0] = {7, nativeBank.get(), false};
        const auto nativeBefore = native.alignment[0];
        unsigned frames = 999;

        const auto plan23 = delayPlan(23);
        // Fault 1: snapshot copy itself fails before estimate/apply.
        armAllocationFault(1);
        CHECK(!target.configureApproved(2, matrix, plan23, bind));
        CHECK(!allocationFaultArmed && allocationFaultCount == 1);
        CHECK(!dual.configured(0) &&
              dual.highestControlVersion(0) == 2 &&
              !target.planReceipt().valid() && !target.hasLaneTicket());
        CHECK(!target.compensation(targetReceipt, 1, 3, frames));
        CHECK(!target.projectNativeAlignment(native, targetReceipt, 0, 1, 3,
                                             nativeBank.get()));
        CHECK(native.alignment[0].frames == nativeBefore.frames &&
              native.alignment[0].storage == nativeBefore.storage &&
              !native.alignment[0].reset);
        CHECK(dual.configured(1) && peer.planReceipt() == peerReceipt &&
              peer.laneTicket() == peerTicket && dual.epoch(1) == peerEpoch &&
              dual.highestControlVersion(1) == 1);

        // Recover target with a newer version, then fail inside the bank
        // assembly after the read-only estimate has reported success.
        CHECK(target.configureApproved(3, matrix, delayPlan(19), bind));
        const auto recoveredReceipt = target.planReceipt();
        CHECK(recoveredReceipt.valid() &&
              recoveredReceipt.planOwner != targetReceipt.planOwner);
        CHECK(!target.compensation(targetReceipt, 1, 3, frames));
        CHECK(target.compensation(recoveredReceipt, 1, 3, frames) && frames == 19);
        armAllocationFault(3);
        CHECK(!target.configureApproved(4, matrix, plan23, bind));
        CHECK(!allocationFaultArmed && allocationFaultCount == 3);
        CHECK(!dual.configured(0) &&
              dual.highestControlVersion(0) == 4 &&
              !target.planReceipt().valid() && !target.hasLaneTicket());
        CHECK(!target.compensation(recoveredReceipt, 1, 3, frames));
        CHECK(!target.projectNativeAlignment(native, recoveredReceipt, 0, 1, 3,
                                             nativeBank.get()));
        CHECK(native.alignment[0].frames == nativeBefore.frames &&
              native.alignment[0].storage == nativeBefore.storage &&
              !native.alignment[0].reset);
        CHECK(dual.configured(1) && peer.planReceipt() == peerReceipt &&
              peer.laneTicket() == peerTicket && dual.epoch(1) == peerEpoch);

        // Replay of the consumed failed version fails closed; a strictly
        // newer version installs fresh and refuses both old target receipts.
        CHECK(!target.configureApproved(4, matrix, plan23, bind));
        CHECK(!dual.configured(0) && dual.highestControlVersion(0) == 4);
        CHECK(target.configureApproved(5, matrix, delayPlan(17), bind));
        const auto freshReceipt = target.planReceipt();
        CHECK(freshReceipt.valid() &&
              freshReceipt.planOwner != recoveredReceipt.planOwner &&
              freshReceipt.planOwner != targetReceipt.planOwner);
        CHECK(!target.compensation(targetReceipt, 1, 3, frames));
        CHECK(!target.compensation(recoveredReceipt, 1, 3, frames));
        CHECK(target.compensation(freshReceipt, 1, 3, frames) && frames == 17);

        // Peer snapshot and pending pulse history never moved across any of
        // the target failures or recoveries.
        CHECK(peer.planReceipt() == peerReceipt &&
              peer.laneTicket() == peerTicket && dual.epoch(1) == peerEpoch &&
              dual.highestControlVersion(1) == 1);
        std::vector<Frame> peerTail(64, Frame{0.0f, 0.0f});
        std::vector<Frame> peerTailOut(64, Frame{0.0f, 0.0f});
        CHECK(peer.processPlanned(peerReceipt, InputId::HostMic, 1, 3,
                                  peerTail, peerTailOut));
        CHECK(firstNonzero(peerTailOut) == 6);
        CHECK(peerTailOut[6].l == 0.75f && peerTailOut[6].r == -0.25f);
    }

    // Staged multi-output projection for one approved plan validates every
    // target before committing: distinct outputs update together, while a
    // duplicate/conflicting same-output or bad final target leaves all
    // previous native alignments, storage and reset flags untouched.
    {
        using Scope = synthetic_rnd::SyntheticListenerLaneScope;
        const auto dualJoin = LA::compute(
            {nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 37),
             nd(3, NodeClass::passthrough), nd(4, NodeClass::processing, 11),
             nd(5, NodeClass::passthrough)},
            {{1, 3}, {2, 3}, {1, 5}, {4, 5}});
        const std::vector<Binding> bindings{
            {1, 3, InputId::HostMic}, {2, 3, InputId::HostMic},
            {1, 5, InputId::HostMic}, {4, 5, InputId::HostMic}};
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        ObservedListenerDelaySession session;
        Scope lane(1, session, 0);
        CHECK(lane.beginClock() &&
              lane.configureApproved(1, matrix, dualJoin, bindings));
        const auto receipt = lane.planReceipt();
        CHECK(dualJoin.ok() && receipt.valid());

        auto bank0 = std::make_unique<SyncBank>();
        auto bank1 = std::make_unique<SyncBank>();
        auto sentinel = std::make_unique<SyncBank>();
        Matrix native = matrix;
        native.alignment[2] = {7, sentinel.get(), false};
        const Scope::NativeAlignmentTarget targets[]{
            {0, 1, 3, bank0.get()}, {1, 1, 5, bank1.get()}};
        CHECK(lane.projectNativeAlignments(native, receipt, targets));
        CHECK(native.alignment[0].frames == 37 &&
              native.alignment[0].storage == bank0.get() &&
              native.alignment[0].reset &&
              native.alignment[1].frames == 11 &&
              native.alignment[1].storage == bank1.get() &&
              native.alignment[1].reset &&
              native.alignment[2].frames == 7 &&
              native.alignment[2].storage == sentinel.get() &&
              !native.alignment[2].reset);

        const auto committed = native.alignment;
        const Scope::NativeAlignmentTarget duplicateSame[]{
            {0, 1, 5, bank0.get()}, {0, 1, 5, bank0.get()}};
        const Scope::NativeAlignmentTarget conflicting[]{
            {0, 1, 3, bank0.get()}, {1, 1, 5, bank1.get()},
            {1, 1, 3, bank0.get()}};
        const Scope::NativeAlignmentTarget badLast[]{
            {0, 1, 3, bank0.get()}, {1, 1, 5, bank1.get()},
            {2, 3, 5, sentinel.get()}}; // 3->5 is not a legal plan edge.
        const Scope::NativeAlignmentTarget missingStorage[]{
            {0, 1, 3, bank0.get()}, {1, 1, 5, nullptr}};
        CHECK(!lane.projectNativeAlignments(native, receipt, duplicateSame));
        CHECK(!lane.projectNativeAlignments(native, receipt, conflicting));
        CHECK(!lane.projectNativeAlignments(native, receipt, badLast));
        CHECK(!lane.projectNativeAlignments(native, receipt, missingStorage));
        for (unsigned i = 0; i < maxOutputs; ++i) {
            CHECK(native.alignment[i].frames == committed[i].frames &&
                  native.alignment[i].storage == committed[i].storage &&
                  native.alignment[i].reset == committed[i].reset);
        }
        CHECK(!lane.projectNativeAlignments(
            native, receipt, std::span<const Scope::NativeAlignmentTarget>{}));
    }

    // A small multi-output graph commits all targets from one approved plan
    // in a single staged projection; duplicate/conflicting same-output or a
    // bad last target leaves every previous native alignment untouched.
    // Later target-plan rejection invalidates its old receipt so the old
    // batch cannot republish, while the peer lane's ticket, receipt, epoch
    // and pending delayed history remain usable and exact.
    {
        using Scope = synthetic_rnd::SyntheticListenerLaneScope;
        const auto dualJoin = LA::compute(
            {nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 37),
             nd(3, NodeClass::passthrough), nd(4, NodeClass::processing, 11),
             nd(5, NodeClass::passthrough)},
            {{1, 3}, {2, 3}, {1, 5}, {4, 5}});
        const std::vector<Binding> bindings{
            {1, 3, InputId::HostMic}, {2, 3, InputId::HostMic},
            {1, 5, InputId::HostMic}, {4, 5, InputId::HostMic}};
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        ObservedListenerDelaySession dual;
        Scope target(1, dual, 0), peer(2, dual, 1);
        CHECK(target.beginClock() && peer.beginClock());
        CHECK(target.configureApproved(1, matrix, dualJoin, bindings));
        CHECK(peer.configureApproved(1, matrix, delayPlan(13),
                                     bindBoth(InputId::HostMic)));
        const auto targetReceipt = target.planReceipt();
        const auto peerReceipt = peer.planReceipt();
        const auto peerTicket = peer.laneTicket();
        const auto peerEpoch = dual.epoch(1);
        CHECK(targetReceipt.valid() && peerReceipt.valid());

        // Stage a delayed peer pulse before target projection or rejection.
        std::vector<Frame> peerPending(5, Frame{0.0f, 0.0f});
        peerPending[0] = Frame{0.75f, -0.25f};
        CHECK(peer.processPlanned(
            peerReceipt, InputId::HostMic, 1, 3,
            std::span<const Frame>(peerPending.data(), peerPending.size()),
            std::span<Frame>(peerPending.data(), peerPending.size())));
        CHECK(firstNonzero(peerPending) == -1);

        auto bank0 = std::make_unique<SyncBank>();
        auto bank1 = std::make_unique<SyncBank>();
        auto old0 = std::make_unique<SyncBank>();
        auto old1 = std::make_unique<SyncBank>();
        auto old2 = std::make_unique<SyncBank>();
        Matrix native = matrix;
        native.alignment[0] = {5, old0.get(), false};
        native.alignment[1] = {7, old1.get(), false};
        native.alignment[2] = {9, old2.get(), false};
        const Scope::NativeAlignmentTarget valid[]{
            {0, 1, 3, bank0.get()}, {1, 1, 5, bank1.get()},
            {2, 2, 3, old2.get()}}; // Legal zero edge clears storage.
        CHECK(target.projectNativeAlignments(native, targetReceipt, valid));
        CHECK(native.alignment[0].frames == 37 &&
              native.alignment[0].storage == bank0.get() &&
              native.alignment[0].reset &&
              native.alignment[1].frames == 11 &&
              native.alignment[1].storage == bank1.get() &&
              native.alignment[1].reset &&
              native.alignment[2].frames == 0 &&
              native.alignment[2].storage == nullptr &&
              native.alignment[2].reset &&
              native.alignment[3].frames == 0 &&
              native.alignment[3].storage == nullptr &&
              !native.alignment[3].reset);
        const auto committed = native.alignment;

        const Scope::NativeAlignmentTarget duplicate[]{
            {0, 1, 3, bank0.get()}, {1, 1, 5, bank1.get()},
            {1, 1, 5, bank1.get()}};
        const Scope::NativeAlignmentTarget conflicting[]{
            {0, 1, 3, bank0.get()}, {1, 1, 5, bank1.get()},
            {1, 1, 3, bank0.get()}};
        const Scope::NativeAlignmentTarget badLast[]{
            {0, 1, 5, bank0.get()}, {1, 1, 3, bank1.get()},
            {3, 3, 5, nullptr}};
        const Scope::NativeAlignmentTarget outOfShape[]{
            {0, 1, 3, bank0.get()}, {maxOutputs, 1, 5, bank1.get()}};
        Matrix twoOutputs = native;
        twoOutputs.outputs = 2;
        const Scope::NativeAlignmentTarget inactiveOutput[]{
            {0, 1, 3, bank0.get()}, {2, 1, 5, bank1.get()}};
        const auto twoBefore = twoOutputs.alignment;
        CHECK(!target.projectNativeAlignments(native, targetReceipt, duplicate));
        CHECK(!target.projectNativeAlignments(native, targetReceipt, conflicting));
        CHECK(!target.projectNativeAlignments(native, targetReceipt, badLast));
        CHECK(!target.projectNativeAlignments(native, targetReceipt, outOfShape));
        CHECK(!target.projectNativeAlignments(twoOutputs, targetReceipt,
                                              inactiveOutput));
        for (unsigned i = 0; i < maxOutputs; ++i) {
            CHECK(native.alignment[i].frames == committed[i].frames &&
                  native.alignment[i].storage == committed[i].storage &&
                  native.alignment[i].reset == committed[i].reset);
            CHECK(twoOutputs.alignment[i].frames == twoBefore[i].frames &&
                  twoOutputs.alignment[i].storage == twoBefore[i].storage &&
                  twoOutputs.alignment[i].reset == twoBefore[i].reset);
        }

        // A rejected target update consumes its version, invalidates its
        // receipt and cannot republish the old batch; native alignments and
        // the peer lane survive.
        const auto invalid = LA::compute(
            {nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)},
            {{1, 2}, {2, 1}});
        CHECK(!target.configureApproved(2, matrix, invalid, bindings));
        CHECK(!target.planReceipt().valid() && !dual.configured(0) &&
              dual.highestControlVersion(0) == 2);
        CHECK(!target.projectNativeAlignments(native, targetReceipt, valid));
        for (unsigned i = 0; i < maxOutputs; ++i) {
            CHECK(native.alignment[i].frames == committed[i].frames &&
                  native.alignment[i].storage == committed[i].storage &&
                  native.alignment[i].reset == committed[i].reset);
        }
        CHECK(peer.planReceipt() == peerReceipt &&
              peer.laneTicket() == peerTicket && dual.epoch(1) == peerEpoch &&
              dual.configured(1) && dual.currentTicket(1) == peerTicket);

        // The peer's pre-staged delayed pulse still emerges at delay 13
        // minus 5 staged frames, unaffected by target invalidation.
        std::vector<Frame> peerTail(32, Frame{0.0f, 0.0f});
        std::vector<Frame> peerTailOut(32, Frame{0.0f, 0.0f});
        CHECK(peer.processPlanned(peerReceipt, InputId::HostMic, 1, 3,
                                  peerTail, peerTailOut));
        CHECK(firstNonzero(peerTailOut) == 8);
        CHECK(peerTailOut[8].l == 0.75f && peerTailOut[8].r == -0.25f);
    }

    // Staged Matrix projection budget and control-side failure recovery:
    // the fixed candidate Matrix plus bounded alignment staging and approved
    // plan snapshot are accounted separately from committed rings. Injection
    // faults during replacement-plan install consume the target version and
    // invalidate its receipt without touching the previously committed native
    // multi-output path or the peer lane's pending history; the next newer
    // approved candidate commits atomically afterward.
    {
        using Scope = synthetic_rnd::SyntheticListenerLaneScope;
        static_assert(Scope::maxNativeTargets == maxOutputs);
        static_assert(Scope::stagedMatrixBytes == sizeof(Matrix));
        static_assert(Scope::stagedProjectionBytes ==
                      sizeof(Matrix) + maxOutputs * sizeof(Alignment));
        static_assert(ListenerDelaySession::stagedNativeMatrixBytes ==
                      Scope::stagedProjectionBytes);
        static_assert(ListenerDelaySession::controlMetadataBytes >
                      ListenerDelaySession::bindingsMetadataBytes +
                          ListenerDelaySession::stagedNativeMatrixBytes);
        static_assert(ListenerDelaySession::metadataBudgetBytes ==
                      LatencyCompensatorBank::metadataBudgetBytes +
                          ListenerDelaySession::controlMetadataBytes);
        const auto dualJoin = [&](unsigned first, unsigned second) {
            return LA::compute(
                {nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, first),
                 nd(3, NodeClass::passthrough), nd(4, NodeClass::processing, second),
                 nd(5, NodeClass::passthrough)},
                {{1, 3}, {2, 3}, {1, 5}, {4, 5}});
        };
        const std::vector<Binding> bindings{
            {1, 3, InputId::HostMic}, {2, 3, InputId::HostMic},
            {1, 5, InputId::HostMic}, {4, 5, InputId::HostMic}};
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        ObservedListenerDelaySession dual;
        Scope target(1, dual, 0), peer(2, dual, 1);
        CHECK(target.beginClock() && peer.beginClock());
        const auto plan0 = dualJoin(37, 11);
        CHECK(target.configureApproved(1, matrix, plan0, bindings));
        CHECK(peer.configureApproved(1, matrix, delayPlan(13),
                                     bindBoth(InputId::HostMic)));
        const auto oldReceipt = target.planReceipt();
        const auto peerReceipt = peer.planReceipt();
        const auto peerTicket = peer.laneTicket();
        const auto peerEpoch = dual.epoch(1);
        CHECK(oldReceipt.valid() && peerReceipt.valid());

        std::vector<Frame> peerPending(5, Frame{0.0f, 0.0f});
        peerPending[0] = Frame{0.75f, -0.25f};
        CHECK(peer.processPlanned(
            peerReceipt, InputId::HostMic, 1, 3,
            std::span<const Frame>(peerPending.data(), peerPending.size()),
            std::span<Frame>(peerPending.data(), peerPending.size())));
        CHECK(firstNonzero(peerPending) == -1);

        auto bank0 = std::make_unique<SyncBank>();
        auto bank1 = std::make_unique<SyncBank>();
        auto bank2 = std::make_unique<SyncBank>();
        auto bank3 = std::make_unique<SyncBank>();
        Matrix native = matrix;
        native.alignment[2] = {5, bank2.get(), false};
        const Scope::NativeAlignmentTarget oldTargets[]{
            {0, 1, 3, bank0.get()}, {1, 1, 5, bank1.get()}};
        CHECK(target.projectNativeAlignments(native, oldReceipt, oldTargets));
        const auto committed = native.alignment;
        CHECK(committed[0].frames == 37 && committed[1].frames == 11 &&
              committed[2].frames == 5 && committed[2].storage == bank2.get() &&
              !committed[2].reset);

        // Fault 1: approved snapshot copy fails before estimate/install.
        const auto plan23 = dualJoin(23, 13);
        armAllocationFault(1);
        CHECK(!target.configureApproved(2, matrix, plan23, bindings));
        CHECK(!allocationFaultArmed && allocationFaultCount == 1);
        CHECK(!dual.configured(0) && dual.highestControlVersion(0) == 2 &&
              !target.planReceipt().valid());
        CHECK(!target.projectNativeAlignments(native, oldReceipt, oldTargets));
        for (unsigned i = 0; i < maxOutputs; ++i) {
            CHECK(native.alignment[i].frames == committed[i].frames &&
                  native.alignment[i].storage == committed[i].storage &&
                  native.alignment[i].reset == committed[i].reset);
        }
        CHECK(peer.planReceipt() == peerReceipt &&
              peer.laneTicket() == peerTicket && dual.epoch(1) == peerEpoch);

        // Next available newer candidate commits, and the old receipt stays
        // refused even after the new plan is installed.
        const auto plan19 = dualJoin(19, 7);
        CHECK(target.configureApproved(3, matrix, plan19, bindings));
        const auto receipt19 = target.planReceipt();
        CHECK(receipt19.valid() && receipt19.planOwner != oldReceipt.planOwner);
        const Scope::NativeAlignmentTarget newTargets[]{
            {0, 1, 3, bank2.get()}, {1, 1, 5, bank3.get()}};
        const auto beforeNew = native.alignment;
        CHECK(!target.projectNativeAlignments(native, oldReceipt, oldTargets));
        for (unsigned i = 0; i < maxOutputs; ++i) {
            CHECK(native.alignment[i].frames == beforeNew[i].frames &&
                  native.alignment[i].storage == beforeNew[i].storage &&
                  native.alignment[i].reset == beforeNew[i].reset);
        }
        CHECK(target.projectNativeAlignments(native, receipt19, newTargets));
        CHECK(native.alignment[0].frames == 19 &&
              native.alignment[0].storage == bank2.get() &&
              native.alignment[1].frames == 7 &&
              native.alignment[1].storage == bank3.get() &&
              native.alignment[2].frames == 5 &&
              native.alignment[2].storage == bank2.get() &&
              !native.alignment[2].reset);
        const auto committed19 = native.alignment;

        // Fault 3: bank assembly fails after read-only estimate succeeds.
        armAllocationFault(3);
        CHECK(!target.configureApproved(4, matrix, plan23, bindings));
        CHECK(!allocationFaultArmed && allocationFaultCount == 3);
        CHECK(!dual.configured(0) && dual.highestControlVersion(0) == 4 &&
              !target.planReceipt().valid());
        CHECK(!target.projectNativeAlignments(native, receipt19, newTargets));
        CHECK(!target.projectNativeAlignments(native, oldReceipt, oldTargets));
        for (unsigned i = 0; i < maxOutputs; ++i) {
            CHECK(native.alignment[i].frames == committed19[i].frames &&
                  native.alignment[i].storage == committed19[i].storage &&
                  native.alignment[i].reset == committed19[i].reset);
        }

        // Next newer candidate after the assembly fault installs normally;
        // the peer lane and its pre-staged delayed pulse are untouched.
        const auto plan17 = dualJoin(17, 5);
        CHECK(target.configureApproved(5, matrix, plan17, bindings));
        const auto freshReceipt = target.planReceipt();
        CHECK(freshReceipt.valid() &&
              freshReceipt.planOwner != oldReceipt.planOwner &&
              freshReceipt.planOwner != receipt19.planOwner);
        CHECK(!target.projectNativeAlignments(native, oldReceipt, oldTargets));
        CHECK(!target.projectNativeAlignments(native, receipt19, newTargets));
        const Scope::NativeAlignmentTarget freshTargets[]{
            {0, 1, 3, bank1.get()}, {1, 1, 5, bank0.get()}};
        CHECK(target.projectNativeAlignments(native, freshReceipt, freshTargets));
        CHECK(native.alignment[0].frames == 17 &&
              native.alignment[0].storage == bank1.get() &&
              native.alignment[1].frames == 5 &&
              native.alignment[1].storage == bank0.get() &&
              native.alignment[2].frames == 5 &&
              native.alignment[2].storage == bank2.get() &&
              !native.alignment[2].reset &&
              peer.planReceipt() == peerReceipt &&
              peer.laneTicket() == peerTicket && dual.epoch(1) == peerEpoch &&
              dual.currentTicket(1) == peerTicket);
        std::vector<Frame> peerTail(32, Frame{0.0f, 0.0f});
        std::vector<Frame> peerTailOut(32, Frame{0.0f, 0.0f});
        CHECK(peer.processPlanned(peerReceipt, InputId::HostMic, 1, 3,
                                  peerTail, peerTailOut));
        CHECK(firstNonzero(peerTailOut) == 8);
        CHECK(peerTailOut[8].l == 0.75f && peerTailOut[8].r == -0.25f);
    }

    // The pure planner and generic R&D lane keep accepting another sample
    // rate, but native projection binds the 48 kHz Mixer clock: a legal
    // 96 kHz plan cannot install a wrong-duration alignment into the 48 kHz
    // native Matrix. The current receipt and peer lane stay usable and the
    // previous native alignment remains untouched.
    {
        using Scope = synthetic_rnd::SyntheticListenerLaneScope;
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        ObservedListenerDelaySession dual;
        Scope target(1, dual, 0), peer(2, dual, 1);
        CHECK(target.beginClock() && peer.beginClock());
        CHECK(target.configureApproved(1, matrix, delayPlan(37),
                                       bindBoth(InputId::HostMic)));
        CHECK(peer.configureApproved(1, matrix, delayPlan(11),
                                     bindBoth(InputId::HostMic)));
        auto nativeBank = std::make_unique<SyncBank>();
        Matrix native = matrix;
        native.alignment[0] = {7, nativeBank.get(), false};
        native.alignment[1] = {0, nullptr, false};
        const auto otherRate = LA::compute(
            {LA::Node{1, NodeClass::passthrough, LA::Clock{96000, 1}, 0, 0, false},
             LA::Node{2, NodeClass::processing, LA::Clock{96000, 1}, 480, 0, false},
             LA::Node{3, NodeClass::passthrough, LA::Clock{96000, 1}, 0, 0, false}},
            {{1, 3}, {2, 3}});
        CHECK(otherRate.ok() && otherRate.clock().sampleRate == 96000);
        const auto firstReceipt = target.planReceipt();
        CHECK(target.configureApproved(2, matrix, otherRate,
                                       bindBoth(InputId::HostMic)));
        const auto otherReceipt = target.planReceipt();
        CHECK(otherReceipt.valid() && otherReceipt != firstReceipt &&
              dual.configured(0) && dual.highestControlVersion(0) == 2);
        const auto before = native.alignment;
        CHECK(!target.projectNativeAlignment(native, otherReceipt, 0, 1, 3,
                                             nativeBank.get()));
        const Scope::NativeAlignmentTarget batch[]{
            {0, 1, 3, nativeBank.get()}, {1, 1, 3, nativeBank.get()}};
        CHECK(!target.projectNativeAlignments(native, otherReceipt, batch));
        for (unsigned i = 0; i < maxOutputs; ++i)
            CHECK(native.alignment[i].frames == before[i].frames &&
                  native.alignment[i].storage == before[i].storage &&
                  native.alignment[i].reset == before[i].reset);
        CHECK(peer.planReceipt().valid() && peer.laneTicket().valid() &&
              dual.configured(1));
    }

    // Staged projection is a synchronous current-Matrix transaction: a legal
    // external update made after the receipt/targets were obtained (peer lane
    // projection, native alignment replacement and unrelated matrix fields)
    // is sampled into the candidate and preserved on every non-target field.
    // The same current receipt/targets then commit only their explicit
    // outputs, and an old receipt remains refused after plan replacement.
    {
        using Scope = synthetic_rnd::SyntheticListenerLaneScope;
        const auto dualJoin = LA::compute(
            {nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 29),
             nd(3, NodeClass::passthrough), nd(4, NodeClass::processing, 7),
             nd(5, NodeClass::passthrough)},
            {{1, 3}, {2, 3}, {1, 5}, {4, 5}});
        const std::vector<Binding> bindings{
            {1, 3, InputId::HostMic}, {2, 3, InputId::HostMic},
            {1, 5, InputId::HostMic}, {4, 5, InputId::HostMic}};
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        open(matrix, InputId::HostMic, 2);
        open(matrix, InputId::PhoneMic, 2);
        matrix.modes[3] = BusMode::swap;
        ObservedListenerDelaySession dual;
        Scope target(1, dual, 0), peer(2, dual, 1);
        CHECK(target.beginClock() && peer.beginClock());
        CHECK(target.configureApproved(1, matrix, dualJoin, bindings));
        CHECK(peer.configureApproved(1, matrix, delayPlan(13),
                                     bindBoth(InputId::HostMic)));
        const auto targetReceipt = target.planReceipt();
        const auto peerReceipt = peer.planReceipt();
        CHECK(targetReceipt.valid() && peerReceipt.valid());

        auto targetBank0 = std::make_unique<SyncBank>();
        auto targetBank1 = std::make_unique<SyncBank>();
        auto peerBank = std::make_unique<SyncBank>();
        auto nativeBank = std::make_unique<SyncBank>();
        Matrix native = matrix;
        native.alignment[0] = {3, nativeBank.get(), false};
        native.alignment[3] = {5, nativeBank.get(), true};
        const Scope::NativeAlignmentTarget targets[]{
            {0, 1, 3, targetBank0.get()}, {1, 1, 5, targetBank1.get()}};

        // External legal updates after the target receipt and target list
        // were obtained: peer lane projects output 2, native alignment 3 is
        // replaced, and unrelated Matrix fields are edited.
        CHECK(peer.projectNativeAlignment(native, peerReceipt, 2, 1, 3,
                                          peerBank.get()));
        native.alignment[3] = {9, nativeBank.get(), false};
        native.sends[4][1] = {0.25f, 0.5f};
        native.modes[1] = BusMode::mono;
        native.restart[2][0] = true;
        const auto externalOnly = native;

        CHECK(target.projectNativeAlignments(native, targetReceipt, targets));
        CHECK(native.alignment[0].frames == 29 &&
              native.alignment[0].storage == targetBank0.get() &&
              native.alignment[0].reset &&
              native.alignment[1].frames == 7 &&
              native.alignment[1].storage == targetBank1.get() &&
              native.alignment[1].reset);
        CHECK(native.alignment[2].frames == 13 &&
              native.alignment[2].storage == peerBank.get() &&
              native.alignment[2].reset &&
              native.alignment[3].frames == 9 &&
              native.alignment[3].storage == nativeBank.get() &&
              !native.alignment[3].reset);
        CHECK(native.sends[4][1].l == externalOnly.sends[4][1].l &&
              native.sends[4][1].r == externalOnly.sends[4][1].r &&
              native.modes[1] == BusMode::mono &&
              native.restart[2][0]);

        // A plan replacement invalidates the old receipt; the current Matrix
        // (already externally updated) stays untouched on refusal.
        const auto committed = native;
        const auto replacement = LA::compute(
            {nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 17),
             nd(3, NodeClass::passthrough)},
            {{1, 3}, {2, 3}});
        CHECK(target.configureApproved(2, matrix, replacement,
                                       bindBoth(InputId::HostMic)));
        CHECK(!target.projectNativeAlignments(native, targetReceipt, targets));
        for (unsigned i = 0; i < maxOutputs; ++i)
            CHECK(native.alignment[i].frames == committed.alignment[i].frames &&
                  native.alignment[i].storage == committed.alignment[i].storage &&
                  native.alignment[i].reset == committed.alignment[i].reset);
        CHECK(native.modes[1] == BusMode::mono && native.restart[2][0]);
    }

    // Repeating the exact staged projection from the same plan/receipt is an
    // idempotent control-side no-op (bounded target check, no Matrix recopy);
    // clearing the reset flag still makes the next projection re-arm it.
    {
        using Scope = synthetic_rnd::SyntheticListenerLaneScope;
        const auto plan = LA::compute(
            {nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 29),
             nd(3, NodeClass::passthrough), nd(4, NodeClass::processing, 7),
             nd(5, NodeClass::passthrough)},
            {{1, 3}, {2, 3}, {1, 5}, {4, 5}});
        const std::vector<Binding> bindings{
            {1, 3, InputId::HostMic}, {2, 3, InputId::HostMic},
            {1, 5, InputId::HostMic}, {4, 5, InputId::HostMic}};
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        ObservedListenerDelaySession session;
        Scope lane(1, session, 0);
        CHECK(lane.beginClock() &&
              lane.configureApproved(1, matrix, plan, bindings));
        const auto receipt = lane.planReceipt();
        auto bank0 = std::make_unique<SyncBank>();
        auto bank2 = std::make_unique<SyncBank>();
        auto sentinel = std::make_unique<SyncBank>();
        Matrix native = matrix;
        native.alignment[3] = {5, sentinel.get(), false};
        const Scope::NativeAlignmentTarget targets[]{
            {0, 1, 3, bank0.get()}, {2, 1, 5, bank2.get()}};
        CHECK(lane.projectNativeAlignments(native, receipt, targets));
        const auto committed = native;
        CHECK(lane.projectNativeAlignments(native, receipt, targets));
        for (unsigned i = 0; i < maxOutputs; ++i)
            CHECK(native.alignment[i].frames == committed.alignment[i].frames &&
                  native.alignment[i].storage == committed.alignment[i].storage &&
                  native.alignment[i].reset == committed.alignment[i].reset);
        native.alignment[0].reset = false;
        CHECK(lane.projectNativeAlignments(native, receipt, targets) &&
              native.alignment[0].reset &&
              native.alignment[2].reset &&
              native.alignment[0].frames == 29 &&
              native.alignment[2].frames == 7 &&
              !native.alignment[3].reset);
        // A malformed Matrix claiming more than maxOutputs is refused by
        // both projection forms without touching any alignment field.
        Matrix oversized = native;
        oversized.outputs = maxOutputs + 1;
        const auto oversizedBefore = oversized;
        CHECK(!lane.projectNativeAlignment(oversized, receipt, 0, 1, 3,
                                           bank0.get()));
        CHECK(!lane.projectNativeAlignments(oversized, receipt, targets));
        for (unsigned i = 0; i < maxOutputs; ++i)
            CHECK(oversized.alignment[i].frames == oversizedBefore.alignment[i].frames &&
                  oversized.alignment[i].storage == oversizedBefore.alignment[i].storage &&
                  oversized.alignment[i].reset == oversizedBefore.alignment[i].reset);
        CHECK(oversized.outputs == maxOutputs + 1);
    }

    // Bounded control/projection path: read-only receipt/budget queries,
    // compensation lookup, single and staged batch projection and one planned
    // edge process perform no heap allocation (assertion uses the same
    // counting operator new; armed with an unreachable fail index so it only
    // counts).
    {
        using Scope = synthetic_rnd::SyntheticListenerLaneScope;
        static_assert(std::is_trivially_copyable_v<Scope::PlanReceipt>);
        static_assert(sizeof(Scope::PlanReceipt) <= 64);
        Matrix matrix = probeMatrix();
        open(matrix, InputId::HostMic, 1);
        auto bank = std::make_unique<SyncBank>();
        ObservedListenerDelaySession session;
        Scope lane(1, session, 0);
        const auto bind = bindBoth(InputId::HostMic);
        const auto plan = delayPlan(37);
        CHECK(lane.beginClock() && lane.configureApproved(1, matrix, plan, bind));
        const auto receipt = lane.planReceipt();
        std::vector<Frame> block(64, Frame{0.0f, 0.0f});
        block[0] = Frame{1.0f, 0.5f};
        Matrix projected = matrix;
        Matrix batched = matrix;
        const Scope::NativeAlignmentTarget batch[]{
            {0, 1, 3, bank.get()}, {1, 2, 3, nullptr}};
        unsigned frames = 0;
        const std::size_t metadata = ListenerDelaySession::metadataBudgetBytes;
        armAllocationFault(std::numeric_limits<std::size_t>::max());
        const bool ok =
            receipt.valid() && lane.planReceipt() == receipt &&
            lane.compensation(receipt, 1, 3, frames) && frames == 37 &&
            session.estimateConfigure(0, 1, matrix, trusted(1), plan, bind).problem ==
                ObservedListenerDelaySession::EstimateProblem::staleControlVersion &&
            session.resourceBudget().metadataBudgetBytes == metadata &&
            metadata >= LatencyCompensatorBank::metadataBudgetBytes +
                            ListenerDelaySession::stagedNativeMatrixBytes &&
            lane.projectNativeAlignment(projected, receipt, 0, 1, 3, bank.get()) &&
            projected.alignment[0].frames == 37 &&
            lane.projectNativeAlignments(batched, receipt, batch) &&
            batched.alignment[0].frames == 37 &&
            batched.alignment[0].storage == bank.get() &&
            batched.alignment[1].frames == 0 &&
            batched.alignment[1].storage == nullptr &&
            lane.processPlanned(receipt, InputId::HostMic, 1, 3,
                                std::span<const Frame>(block.data(), block.size()),
                                std::span<Frame>(block.data(), block.size()));
        const auto allocations = allocationFaultCount;
        allocationFaultArmed = false;
        CHECK(ok && allocations == 0);
    }

    if (failures) { std::cerr << failures << " check(s) failed\n"; return 1; }
    std::cout << "observed_listener_delay_session_tests: ok\n";
    return 0;
}
