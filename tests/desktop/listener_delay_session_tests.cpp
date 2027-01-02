// SPDX-License-Identifier: AGPL-3.0-only
// Single-TU, synthetic, device-free checks for fw::ListenerDelaySession.
// Open/closed-loop proof uses real Frame impulses and different delays on
// two independent listener lanes. Compile directly with g++ -std=c++20.
#include "audio/listener_delay_session.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <span>
#include <type_traits>
#include <vector>

using namespace fw;
using fw::listener_provenance::InputId;
using fw::listener_provenance::ListenerConfig;
using LA = LatencyAlignment;
using Node = LA::Node;
using NodeClass = LA::NodeClass;

static_assert(!std::is_copy_constructible_v<ListenerDelaySession>, "session cannot be copied");
static_assert(!std::is_copy_assignable_v<ListenerDelaySession>, "session cannot be copy-assigned");
static_assert(!std::is_move_constructible_v<ListenerDelaySession>, "session cannot be moved");
static_assert(!std::is_move_assignable_v<ListenerDelaySession>, "session cannot be move-assigned");

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { ++failures; \
    std::cerr << __FILE__ << ':' << __LINE__ << ": CHECK failed: " #cond "\n"; } } while (0)

static ListenerConfig trusted(unsigned listener) {
    return ListenerConfig{listener, true, true};
}

static Node nd(unsigned id, NodeClass kind, unsigned proc = 0) {
    return Node{id, kind, LA::Clock{48000, 1}, proc, 0, false};
}

// Dry node 1 and processing node 2 join at node 3; edge 1->3 receives
// `proc` frames of hard compensation on the early dry branch.
static LA::Plan delayPlan(unsigned proc) {
    return LA::compute(
        {nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, proc),
         nd(3, NodeClass::passthrough)},
        {{1, 3}, {2, 3}});
}

static std::vector<Frame> impulse(std::size_t n) {
    std::vector<Frame> block(n, Frame{0.0f, 0.0f});
    block[0] = Frame{1.0f, 0.5f};
    return block;
}

using Binding = ListenerDelaySession::EdgeSourceBinding;

static std::vector<Binding> bindings(InputId first, InputId second) {
    return {{1, 3, first}, {2, 3, second}};
}

static bool equalFrames(const std::vector<Frame>& a, const std::vector<Frame>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
        [](Frame x, Frame y) { return x.l == y.l && x.r == y.r; });
}

static long firstNonzero(const std::vector<Frame>& v) {
    for (std::size_t i = 0; i < v.size(); ++i)
        if (std::fabs(v[i].l) > 0.5f) return static_cast<long>(i);
    return -1;
}

static std::vector<Frame> run(ListenerDelaySession& session, unsigned slot,
                              ListenerDelaySession::Epoch epoch, InputId source,
                              const std::vector<Frame>& input) {
    std::vector<Frame> output(input.size(), Frame{0.0f, 0.0f});
    const bool ok = session.process(slot, epoch, source, 1, 3, input, output);
    CHECK(ok);
    return ok ? output : std::vector<Frame>{};
}

int main() {
    // Helper fail-closed validation and two-lane baseline.
    {
        ListenerDelaySession session;
        CHECK(ListenerDelaySession::kLaneCount == 2);
        CHECK(!session.configured(0) && !session.configured(1) && !session.configured(2));
        std::vector<Frame> out(4, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, 0, InputId::HostMic, 1, 3, impulse(4), out));
        CHECK(out[0].l == 9.0f && out[3].r == 9.0f);

        const auto plan37 = delayPlan(37);
        CHECK(plan37.ok());
        CHECK(!session.configure(0, ListenerConfig{1, false, true}, 31, plan37, bindings(InputId::HostMic, InputId::HostMic))); // Untrusted.
        CHECK(!session.configure(0, trusted(0), 31, plan37, bindings(InputId::HostMic, InputId::HostMic))); // Listener out of range.
        CHECK(!session.configure(0, trusted(1), 32, plan37, bindings(InputId::HostMic, InputId::HostMic))); // Mask wider than 5 bits.
        CHECK(!session.configure(0, trusted(1), 31, LA::compute({}, {}), bindings(InputId::HostMic, InputId::HostMic))); // Invalid plan.
        CHECK(!session.configured(0));
        CHECK(session.epoch(0) == 0 && session.allowedMask(0) == 0);
        CHECK(session.configure(0, trusted(1), 31, plan37, bindings(InputId::HostMic, InputId::HostMic)));
        CHECK(session.configured(0) && session.epoch(0) == 1);
        CHECK(session.allowedMask(0) == 31); // L1 excludes nothing.
        CHECK(!session.configured(1)); // Other lane untouched.
    }

    // Verified allowed masks remove each listener's fixed exclusions.
    {
        ListenerDelaySession session;
        const auto plan37 = delayPlan(37);
        CHECK(session.configure(0, trusted(1), 31, plan37, bindings(InputId::HostMic, InputId::HostMic)));
        CHECK(session.configure(1, trusted(2), 31, plan37, bindings(InputId::HostMic, InputId::HostMic)));
        CHECK(session.allowedMask(0) == 31); // L1: all five.
        CHECK(session.allowedMask(1) == 15); // L2 excludes PlayerTrack (bit 4).
        CHECK(session.openMask(0) == 31 && session.openMask(1) == 31);
        CHECK(session.epoch(0) == 1 && session.epoch(1) == 1);

        // Excluded source on L2 is refused with output untouched.
        std::vector<Frame> out(8, Frame{9.0f, 9.0f});
        CHECK(!session.process(1, session.epoch(1), InputId::PlayerTrack, 1, 3,
                               impulse(8), out));
        CHECK(out[0].l == 9.0f && out[7].r == 9.0f);
        // Unknown InputId cast is refused too.
        CHECK(!session.process(1, session.epoch(1), static_cast<InputId>(99), 1, 3,
                               impulse(8), out));
        CHECK(out[0].l == 9.0f && out[7].r == 9.0f);
        // Allowed source on the same lane works (HostMic is bit 0).
        const auto l2 = run(session, 1, session.epoch(1), InputId::HostMic, impulse(64));
        CHECK(firstNonzero(l2) == 37);
        // HostMic works on L1 too, with the same edge but independent bank.
        const auto l1 = run(session, 0, session.epoch(0), InputId::HostMic, impulse(64));
        CHECK(firstNonzero(l1) == 37);
    }

    // Different delays on the two independent lanes. Changing one lane's
    // mask/epoch only clears that lane's bank history, never the other's.
    {
        ListenerDelaySession session;
        const auto plan37 = delayPlan(37);
        const auto plan11 = delayPlan(11);
        CHECK(session.configure(0, trusted(1), 31, plan37, bindings(InputId::HostMic, InputId::HostMic))); // Lane 0 delay 37.
        CHECK(session.configure(1, trusted(2), 31, plan11, bindings(InputId::HostMic, InputId::HostMic))); // Lane 1 delay 11.
        CHECK(session.allowedMask(0) == 31 && session.allowedMask(1) == 15);

        // Feed an impulse at frame 0 into both lanes, only 20 frames each.
        const auto lane0In = impulse(20);
        const auto lane1In = impulse(20);
        std::vector<Frame> lane0Out(20, Frame{0.0f, 0.0f});
        std::vector<Frame> lane1Out(20, Frame{0.0f, 0.0f});
        CHECK(session.process(0, session.epoch(0), InputId::HostMic, 1, 3, lane0In, lane0Out));
        CHECK(session.process(1, session.epoch(1), InputId::HostMic, 1, 3, lane1In, lane1Out));
        // Delay 37 has not surfaced yet. Delay 11 surfaced at frame 11.
        CHECK(firstNonzero(lane0Out) == -1);
        CHECK(firstNonzero(lane1Out) == 11);

        const auto epoch0Before = session.epoch(0);
        const auto epoch1Before = session.epoch(1);

        // Change only lane 1's caller mask (open all voice bits except
        // PlayerTrack) -> lane 1 clears history and advances epoch.
        CHECK(session.setOpenMask(1, 15));
        CHECK(session.openMask(1) == 15);
        CHECK(session.allowedMask(1) == 15); // L2 excludes PlayerTrack, still 15.
        CHECK(session.epoch(1) == epoch1Before + 1);
        CHECK(session.epoch(0) == epoch0Before); // Lane 0 epoch untouched.
        // Old lane 1 epoch is now refused; lane 1 has no stale history.
        std::vector<Frame> stale(16, Frame{9.0f, 9.0f});
        CHECK(!session.process(1, epoch1Before, InputId::HostMic, 1, 3, impulse(16), stale));
        CHECK(stale[0].l == 9.0f && stale[15].r == 9.0f);
        const auto lane1Fresh = run(session, 1, session.epoch(1), InputId::HostMic, impulse(16));
        CHECK(firstNonzero(lane1Fresh) == 11); // New epoch starts empty, no old impulse.

        // Lane 0 history survived lane 1's mask change: the impulse fed
        // before the change still emerges 17 frames into the next block.
        const auto lane0Tail = run(session, 0, session.epoch(0), InputId::HostMic, impulse(64));
        CHECK(firstNonzero(lane0Tail) == 17);
        // And lane 0 accepted its old/current epoch the whole time.
        CHECK(session.epoch(0) == epoch0Before);

        // Now change only lane 0's epoch with beginEpoch: lane 0 clears,
        // lane 1 keeps its history and epoch.
        const auto epoch0 = session.epoch(0);
        const auto epoch1 = session.epoch(1);
        // Put fresh history into both lanes so the isolation is observable.
        std::vector<Frame> sink(20, Frame{0.0f, 0.0f});
        CHECK(session.process(0, epoch0, InputId::HostMic, 1, 3, impulse(20), sink));
        // Lane 1's fresh epoch already had a full 16-frame impulse ending
        // at 11; feed a bit more wait state via a second block would emit
        // it, so we first verify lane 0 reset leaves lane 1 untouched.
        CHECK(session.beginEpoch(0));
        CHECK(session.epoch(0) == epoch0 + 1);
        CHECK(session.epoch(1) == epoch1);
        CHECK(!session.process(0, epoch0, InputId::HostMic, 1, 3, impulse(8), sink));
        // Old lane 0 impulse is gone: a new impulse appears at full delay.
        const auto lane0Reset = run(session, 0, session.epoch(0), InputId::HostMic, impulse(64));
        CHECK(firstNonzero(lane0Reset) == 37);
        // Lane 1 reset via mask change did not disturb lane 0's old
        // epoch, proven above; lane 0's epoch change did not disturb lane 1.
        CHECK(session.epoch(1) == epoch1);

        // Changing lane 1's mask again (15 -> 7) only clears lane 1.
        // Lane 0 has just been fed an impulse tail in lane0Reset? Start a
        // clean history check: feed lane 0 half-delay, then change lane 1.
        const auto lane0Epoch = session.epoch(0);
        const auto lane1Epoch = session.epoch(1);
        std::vector<Frame> half(20, Frame{0.0f, 0.0f});
        CHECK(session.process(0, lane0Epoch, InputId::HostMic, 1, 3, impulse(20), half));
        CHECK(session.setOpenMask(1, 7)); // Mask change on lane 1 only.
        CHECK(session.epoch(1) == lane1Epoch + 1);
        CHECK(session.epoch(0) == lane0Epoch);
        CHECK(session.allowedMask(1) == 7);
        const auto lane0Survives = run(session, 0, lane0Epoch, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(lane0Survives) == 17); // Lane 0 history intact.
    }

    // Failed update preserves the lane's configuration, epoch and history.
    {
        ListenerDelaySession session;
        CHECK(session.configure(0, trusted(1), 31, delayPlan(37), bindings(InputId::HostMic, InputId::HostMic)));
        const auto epoch = session.epoch(0);
        std::vector<Frame> half(20, Frame{0.0f, 0.0f});
        CHECK(session.process(0, epoch, InputId::HostMic, 1, 3, impulse(20), half));
        // Invalid mask update is refused without clearing epoch/history.
        CHECK(!session.setOpenMask(0, 32));
        CHECK(!session.setOpenMask(2, 31));
        CHECK(!session.beginEpoch(9));
        CHECK(session.epoch(0) == epoch);
        CHECK(session.openMask(0) == 31 && session.allowedMask(0) == 31);
        const auto tail = run(session, 0, epoch, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(tail) == 17); // History survived refusals.
        // Unchanged mask is an accepted no-op and does not clear history.
        CHECK(session.setOpenMask(0, 31));
        CHECK(session.epoch(0) == epoch);
    }

    // Plan/edge validation still comes from the bank: unknown edge and
    // size mismatch are refused by process, with output untouched.
    {
        ListenerDelaySession session;
        CHECK(session.configure(0, trusted(1), 31, delayPlan(37), bindings(InputId::HostMic, InputId::HostMic)));
        const auto epoch = session.epoch(0);
        std::vector<Frame> out(4, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, epoch, InputId::HostMic, 1, 9, impulse(4), out));
        CHECK(out[0].l == 9.0f && out[3].r == 9.0f);
        CHECK(!session.process(0, epoch, InputId::HostMic, 1, 3,
                               impulse(4), std::span<Frame>(out.data(), 3)));
        CHECK(out[0].l == 9.0f && out[3].r == 9.0f);
        // In-place processing also works through the session.
        std::vector<Frame> inplace = impulse(64);
        CHECK(session.process(0, epoch, InputId::HostMic, 1, 3,
                              std::span<const Frame>(inplace.data(), inplace.size()),
                              std::span<Frame>(inplace.data(), inplace.size())));
        CHECK(firstNonzero(inplace) == 37);
        // In-place refusal (excluded source on L2) leaves caller storage untouched.
        CHECK(session.configure(1, trusted(2), 31, delayPlan(37), bindings(InputId::HostMic, InputId::HostMic)));
        const auto lane1Epoch = session.epoch(1);
        std::vector<Frame> untrusted = impulse(8);
        const auto snapshot = untrusted;
        CHECK(!session.process(1, lane1Epoch, InputId::PlayerTrack, 1, 3,
                               std::span<const Frame>(untrusted.data(), untrusted.size()),
                               std::span<Frame>(untrusted.data(), untrusted.size())));
        CHECK(equalFrames(untrusted, snapshot));
    }

    // Explicit per-edge trusted source attribution: a source may only drive
    // the edge bound to it; mismatched, unbound or synthetic fake sources
    // fail closed without publishing output or mutating edge history.
    {
        ListenerDelaySession session;
        const auto plan37 = delayPlan(37);
        const auto mixed = bindings(InputId::HostMic, InputId::PhoneMic);
        CHECK(session.configure(0, trusted(1), 31, plan37, mixed));
        const auto epoch = session.epoch(0);

        // Positive: each bound edge accepts its own source and delay.
        const auto hostDry = run(session, 0, epoch, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(hostDry) == 37); // 1->3 carries the hard delay.
        std::vector<Frame> phoneOut(8, Frame{0.0f, 0.0f});
        CHECK(session.process(0, epoch, InputId::PhoneMic, 2, 3, impulse(8), phoneOut));
        CHECK(firstNonzero(phoneOut) == 0); // 2->3 is transparent.

        // Negative: a different allowed source cannot use that edge.
        std::vector<Frame> refused(8, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, epoch, InputId::PhoneMic, 1, 3, impulse(8), refused));
        CHECK(refused[0].l == 9.0f && refused[7].r == 9.0f);
        CHECK(!session.process(0, epoch, InputId::HostMic, 2, 3, impulse(8), refused));
        CHECK(refused[0].l == 9.0f && refused[7].r == 9.0f);
        // Synthetic fake source: valid but unbound TabletMic cannot borrow
        // either edge's identity, history or output slot.
        CHECK(!session.process(0, epoch, InputId::TabletMic, 1, 3, impulse(8), refused));
        CHECK(refused[0].l == 9.0f && refused[7].r == 9.0f);
        CHECK(!session.process(0, epoch, InputId::TabletMic, 2, 3, impulse(8), refused));
        CHECK(refused[0].l == 9.0f && refused[7].r == 9.0f);

        // Refused calls neither write nor drain history: after half-delay on
        // the bound edge, a fake pulse attempt leaves the original tail at 17.
        CHECK(session.beginEpoch(0));
        const auto freshEpoch = session.epoch(0);
        std::vector<Frame> halfOut(20, Frame{0.0f, 0.0f});
        CHECK(session.process(0, freshEpoch, InputId::HostMic, 1, 3, impulse(20), halfOut));
        CHECK(firstNonzero(halfOut) == -1);
        std::vector<Frame> fakeOut(20, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, freshEpoch, InputId::TabletMic, 1, 3, impulse(20), fakeOut));
        CHECK(fakeOut[0].l == 9.0f && fakeOut[19].r == 9.0f);
        const auto tail = run(session, 0, freshEpoch, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(tail) == 17);

        // Excluded source attribution is rejected on L2 (PlayerTrack excluded).
        ListenerDelaySession l2;
        CHECK(!l2.configure(1, trusted(2), 31, plan37,
                            bindings(InputId::PlayerTrack, InputId::HostMic)));
        CHECK(!l2.configured(1));

        // An unbound legal edge (zero-compensation 2->3) is never processable.
        ListenerDelaySession partial;
        const std::vector<Binding> onlyDelayed = {{1, 3, InputId::HostMic}};
        CHECK(partial.configure(0, trusted(1), 31, plan37, onlyDelayed));
        const auto partialEpoch = partial.epoch(0);
        std::vector<Frame> partialOut(4, Frame{9.0f, 9.0f});
        CHECK(!partial.process(0, partialEpoch, InputId::HostMic, 2, 3, impulse(4), partialOut));
        CHECK(partialOut[0].l == 9.0f && partialOut[3].r == 9.0f);

        // Ambiguous or invalid bindings reject configure without disturbing
        // the existing lane's mapping, epoch or history.
        ListenerDelaySession guard;
        CHECK(guard.configure(0, trusted(1), 31, plan37, mixed));
        const auto guardEpoch = guard.epoch(0);
        std::vector<Frame> guardHalf(20, Frame{0.0f, 0.0f});
        CHECK(guard.process(0, guardEpoch, InputId::HostMic, 1, 3, impulse(20), guardHalf));
        const std::vector<Binding> duplicateEdge = {
            {1, 3, InputId::HostMic}, {1, 3, InputId::PhoneMic}, {2, 3, InputId::HostMic}};
        const std::vector<Binding> unknownEdge = {
            {1, 3, InputId::HostMic}, {2, 3, InputId::HostMic}, {1, 9, InputId::HostMic}};
        const std::vector<Binding> badSource = {
            {1, 3, static_cast<InputId>(99)}, {2, 3, InputId::HostMic}};
        const std::vector<Binding> missingCompensation = {{2, 3, InputId::HostMic}};
        CHECK(!guard.configure(0, trusted(1), 31, plan37, duplicateEdge));
        CHECK(!guard.configure(0, trusted(1), 31, plan37, unknownEdge));
        CHECK(!guard.configure(0, trusted(1), 31, plan37, badSource));
        CHECK(!guard.configure(0, trusted(1), 31, plan37, missingCompensation));
        CHECK(guard.epoch(0) == guardEpoch);
        const auto guardTail = run(guard, 0, guardEpoch, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(guardTail) == 17);
        std::vector<Frame> guardRefused(8, Frame{9.0f, 9.0f});
        CHECK(!guard.process(0, guardEpoch, InputId::PhoneMic, 1, 3, impulse(8), guardRefused));
        CHECK(guardRefused[0].l == 9.0f && guardRefused[7].r == 9.0f);
    }

    if (failures) { std::cerr << failures << " check(s) failed\n"; return 1; }
    std::cout << "listener_delay_session_tests: ok\n";
    return 0;
}
