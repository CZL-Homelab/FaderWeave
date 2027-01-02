// SPDX-License-Identifier: AGPL-3.0-only
// Single-TU, synthetic, device-free checks for fw::ListenerDelaySession.
// Open/closed-loop proof uses real Frame impulses and different delays on
// two independent listener lanes. Compile directly with g++ -std=c++20.
#include "audio/listener_delay_session.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <new>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

// Count allocations only inside explicit read-only estimate/resource checks.
// This is a bounded no-allocation acceptance, not a process RSS claim.
static std::size_t newCalls = 0;
static bool countNew = false;
void* operator new(std::size_t size) {
    if (countNew) ++newCalls;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t size) {
    if (countNew) ++newCalls;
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

static_assert(!std::is_copy_constructible_v<ListenerDelaySession>, "session cannot be copied");
static_assert(!std::is_copy_assignable_v<ListenerDelaySession>, "session cannot be copy-assigned");
static_assert(!std::is_move_constructible_v<ListenerDelaySession>, "session cannot be moved");
static_assert(!std::is_move_assignable_v<ListenerDelaySession>, "session cannot be move-assigned");
static_assert(ListenerDelaySession::metadataBudgetBytes ==
              LatencyCompensatorBank::metadataBudgetBytes +
                  ListenerDelaySession::controlMetadataBytes);
static_assert(ListenerDelaySession::controlMetadataBytes >
              ListenerDelaySession::bindingsMetadataBytes);
static_assert(ListenerDelaySession::approvedPlanSnapshotBytes >=
              LatencyAlignment::maxEdges *
                  (sizeof(LatencyAlignment::Edge) +
                   sizeof(LatencyAlignment::Compensation)));

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { ++failures; \
    std::cerr << __FILE__ << ':' << __LINE__ << ": CHECK failed: " #cond "\n"; } } while (0)

static ListenerConfig trusted(unsigned listener) {
    return ListenerConfig{listener, true, true};
}

static Node nd(unsigned id, NodeClass kind, unsigned proc = 0) {
    return Node{id, kind, LA::Clock{48000, 1}, proc, 0, false};
}

static Node ndClock(unsigned id, NodeClass kind, unsigned proc,
                    unsigned rate, unsigned domain) {
    return Node{id, kind, LA::Clock{rate, domain}, proc, 0, false};
}

// Independent per-sample reference for one stateful hard-delay edge,
// deliberately separate from the bounded ring implementation.
class ReferenceDelay {
public:
    explicit ReferenceDelay(unsigned delay) : delay_(delay) {}
    std::vector<Frame> process(const std::vector<Frame>& input) {
        std::vector<Frame> output(input.size(), Frame{0.0f, 0.0f});
        for (std::size_t i = 0; i < input.size(); ++i) {
            if (delay_ == 0) {
                output[i] = input[i];
                continue;
            }
            if (history_.size() >= delay_) {
                output[i] = history_.front();
                history_.pop_front();
            }
            history_.push_back(input[i]);
        }
        return output;
    }
private:
    unsigned delay_ = 0;
    std::deque<Frame> history_;
};

// Dry node 1 and processing node 2 join at node 3; edge 1->3 receives
// `proc` frames of hard compensation on the early dry branch.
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

static std::vector<Frame> impulse(std::size_t n) {
    std::vector<Frame> block(n, Frame{0.0f, 0.0f});
    block[0] = Frame{1.0f, 0.5f};
    return block;
}

using Binding = ListenerDelaySession::EdgeSourceBinding;

static std::vector<Binding> bindings(InputId first, InputId second) {
    return {{1, 3, first}, {2, 3, second}};
}

static std::vector<Binding> bindJoins(unsigned joins, InputId source) {
    std::vector<Binding> out;
    out.reserve(joins);
    for (unsigned j = 0; j < joins; ++j)
        out.push_back({1, 2 + joins + j, source});
    return out;
}

// 64 nodes in four layers of 16 with 128 unique legal edges. Every node
// carries the same hard processing latency, so all joins have zero
// compensation; this exercises the maxEdges binding boundary without
// stateful edge omissions.
static std::vector<Node> layerNodes() {
    std::vector<Node> nodes;
    nodes.reserve(64);
    for (unsigned i = 0; i < 64; ++i)
        nodes.push_back(nd(1000u + i, NodeClass::processing, 7));
    return nodes;
}
static std::vector<LA::Edge> layerEdges() {
    std::vector<LA::Edge> edges;
    edges.reserve(LatencyAlignment::maxEdges);
    const unsigned counts[3] = {43, 43, 42};
    for (unsigned layer = 0; layer < 3; ++layer) {
        unsigned emitted = 0;
        for (unsigned from = 0; from < 16 && emitted < counts[layer]; ++from) {
            for (unsigned to = 0; to < 16 && emitted < counts[layer]; ++to) {
                edges.push_back({1000u + layer * 16u + from,
                                 1000u + (layer + 1u) * 16u + to});
                ++emitted;
            }
        }
    }
    return edges;
}

// 64 nodes / 128 unique legal edges across four 16-node layers. The first
// `mixedJoins` layer-1 joins combine one dry branch with one processing
// branch whose latency cycles through 48000, 47999, 37 and 1, so they own
// exactly one non-zero compensation edge each; remaining joins and later
// layers have equal arrivals and stay zero-compensation. Layer-1 node
// latency normalizes every arrival to 48000 so later edges stay zero.
struct LargeTopology {
    std::vector<Node> nodes;
    std::vector<LA::Edge> edges;
};

static LargeTopology largeTopologyNodesEdges(unsigned mixedJoins) {
    static constexpr unsigned kDelays[4] = {48000, 47999, 37, 1};
    LargeTopology topo;
    topo.nodes.reserve(64);
    for (unsigned i = 0; i < 4; ++i)
        topo.nodes.push_back(nd(i, NodeClass::processing, kDelays[i]));
    for (unsigned i = 4; i < 16; ++i)
        topo.nodes.push_back(nd(i, NodeClass::passthrough));
    for (unsigned j = 0; j < 16; ++j) {
        const unsigned maxInput = j < mixedJoins ? kDelays[j % 4] : 0;
        topo.nodes.push_back(nd(16 + j, NodeClass::processing, 48000 - maxInput));
    }
    for (unsigned i = 0; i < 16; ++i)
        topo.nodes.push_back(nd(32 + i, NodeClass::passthrough));
    for (unsigned i = 0; i < 16; ++i)
        topo.nodes.push_back(nd(48 + i, NodeClass::passthrough));
    topo.edges.reserve(LatencyAlignment::maxEdges);
    for (unsigned j = 0; j < 16; ++j) {
        topo.edges.push_back({4 + (j % 12), 16 + j});
        if (j < mixedJoins)
            topo.edges.push_back({j % 4, 16 + j});
        else
            topo.edges.push_back({4 + ((j + 5) % 12), 16 + j});
    }
    for (unsigned i = 0; i < 3; ++i)
        for (unsigned j = 0; j < 16; ++j)
            topo.edges.push_back({16 + i, 32 + j});
    for (unsigned i = 0; i < 3; ++i)
        for (unsigned j = 0; j < 16; ++j)
            topo.edges.push_back({32 + i, 48 + j});
    return topo;
}

static std::vector<Binding> bindAllEdges(const std::vector<LA::Edge>& edges) {
    std::vector<Binding> out;
    out.reserve(edges.size());
    for (std::size_t i = 0; i < edges.size(); ++i)
        out.push_back({edges[i].from, edges[i].to,
                       static_cast<InputId>(i % listener_provenance::kInputCount)});
    return out;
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
                              const ListenerDelaySession::Ticket& ticket, InputId source,
                              const std::vector<Frame>& input) {
    std::vector<Frame> output(input.size(), Frame{0.0f, 0.0f});
    const bool ok = session.process(slot, ticket, source, 1, 3, input, output);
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
        CHECK(!session.currentTicket(0).valid());
        CHECK(!session.process(0, session.currentTicket(0), InputId::HostMic, 1, 3, impulse(4), out));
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
        CHECK(session.currentTicket(0).valid() && session.currentTicket(0).owner != 0);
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
        const auto lane0Ticket = session.currentTicket(0);
        const auto lane1Ticket = session.currentTicket(1);
        CHECK(lane0Ticket.valid() && lane1Ticket.valid());
        CHECK(lane0Ticket.owner == lane1Ticket.owner &&
              lane0Ticket.epoch == lane1Ticket.epoch &&
              lane0Ticket.lane == 0 && lane1Ticket.lane == 1);
        // A ticket from one lane cannot process the other lane, even with
        // the same owner, epoch, source and plan edge.
        std::vector<Frame> cross(8, Frame{9.0f, 9.0f});
        CHECK(!session.process(1, lane0Ticket, InputId::HostMic, 1, 3, impulse(8), cross));
        CHECK(cross[0].l == 9.0f && cross[7].r == 9.0f);
        CHECK(!session.process(0, lane1Ticket, InputId::HostMic, 1, 3, impulse(8), cross));
        CHECK(cross[0].l == 9.0f && cross[7].r == 9.0f);

        // Excluded source on L2 is refused with output untouched.
        std::vector<Frame> out(8, Frame{9.0f, 9.0f});
        CHECK(!session.process(1, session.currentTicket(1), InputId::PlayerTrack, 1, 3,
                               impulse(8), out));
        CHECK(out[0].l == 9.0f && out[7].r == 9.0f);
        // Unknown InputId cast is refused too.
        CHECK(!session.process(1, session.currentTicket(1), static_cast<InputId>(99), 1, 3,
                               impulse(8), out));
        CHECK(out[0].l == 9.0f && out[7].r == 9.0f);
        // Allowed source on the same lane works (HostMic is bit 0).
        const auto l2 = run(session, 1, session.currentTicket(1), InputId::HostMic, impulse(64));
        CHECK(firstNonzero(l2) == 37);
        // HostMic works on L1 too, with the same edge but independent bank.
        const auto l1 = run(session, 0, session.currentTicket(0), InputId::HostMic, impulse(64));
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
        CHECK(session.process(0, session.currentTicket(0), InputId::HostMic, 1, 3, lane0In, lane0Out));
        CHECK(session.process(1, session.currentTicket(1), InputId::HostMic, 1, 3, lane1In, lane1Out));
        // Delay 37 has not surfaced yet. Delay 11 surfaced at frame 11.
        CHECK(firstNonzero(lane0Out) == -1);
        CHECK(firstNonzero(lane1Out) == 11);

        const auto epoch0Before = session.epoch(0);
        const auto epoch1Before = session.epoch(1);
        const auto ticket0Before = session.currentTicket(0);
        const auto ticket1Before = session.currentTicket(1);

        // Change only lane 1's caller mask (open all voice bits except
        // PlayerTrack) -> lane 1 clears history and advances epoch.
        CHECK(session.setOpenMask(1, 15));
        CHECK(session.openMask(1) == 15);
        CHECK(session.allowedMask(1) == 15); // L2 excludes PlayerTrack, still 15.
        CHECK(session.epoch(1) == epoch1Before + 1);
        CHECK(session.epoch(0) == epoch0Before); // Lane 0 epoch untouched.
        // Old lane 1 epoch is now refused; lane 1 has no stale history.
        std::vector<Frame> stale(16, Frame{9.0f, 9.0f});
        CHECK(!session.process(1, ticket1Before, InputId::HostMic, 1, 3, impulse(16), stale));
        CHECK(stale[0].l == 9.0f && stale[15].r == 9.0f);
        const auto lane1Fresh = run(session, 1, session.currentTicket(1), InputId::HostMic, impulse(16));
        CHECK(firstNonzero(lane1Fresh) == 11); // New epoch starts empty, no old impulse.

        // Lane 0 history survived lane 1's mask change: the impulse fed
        // before the change still emerges 17 frames into the next block.
        const auto lane0Tail = run(session, 0, ticket0Before, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(lane0Tail) == 17);
        // And lane 0 accepted its old/current epoch the whole time.
        CHECK(session.epoch(0) == epoch0Before);

        // Now change only lane 0's epoch with beginEpoch: lane 0 clears,
        // lane 1 keeps its history and epoch.
        const auto epoch0 = session.epoch(0);
        const auto epoch1 = session.epoch(1);
        const auto ticket0BeforeReset = session.currentTicket(0);
        // Put fresh history into both lanes so the isolation is observable.
        std::vector<Frame> sink(20, Frame{0.0f, 0.0f});
        CHECK(session.process(0, ticket0BeforeReset, InputId::HostMic, 1, 3, impulse(20), sink));
        // Lane 1's fresh epoch already had a full 16-frame impulse ending
        // at 11; feed a bit more wait state via a second block would emit
        // it, so we first verify lane 0 reset leaves lane 1 untouched.
        CHECK(session.beginEpoch(0));
        CHECK(session.epoch(0) == epoch0 + 1);
        CHECK(session.epoch(1) == epoch1);
        CHECK(!session.process(0, ticket0BeforeReset, InputId::HostMic, 1, 3, impulse(8), sink));
        CHECK(session.currentTicket(0) != ticket0BeforeReset);
        // Old lane 0 impulse is gone: a new impulse appears at full delay.
        const auto lane0Reset = run(session, 0, session.currentTicket(0), InputId::HostMic, impulse(64));
        CHECK(firstNonzero(lane0Reset) == 37);
        // Lane 1 reset via mask change did not disturb lane 0's old
        // epoch, proven above; lane 0's epoch change did not disturb lane 1.
        CHECK(session.epoch(1) == epoch1);

        // Changing lane 1's mask again (15 -> 7) only clears lane 1.
        // Lane 0 has just been fed an impulse tail in lane0Reset? Start a
        // clean history check: feed lane 0 half-delay, then change lane 1.
        const auto lane0Epoch = session.epoch(0);
        const auto lane1Epoch = session.epoch(1);
        const auto lane0EpochTicket = session.currentTicket(0);
        std::vector<Frame> half(20, Frame{0.0f, 0.0f});
        CHECK(session.process(0, lane0EpochTicket, InputId::HostMic, 1, 3, impulse(20), half));
        CHECK(session.setOpenMask(1, 7)); // Mask change on lane 1 only.
        CHECK(session.epoch(1) == lane1Epoch + 1);
        CHECK(session.epoch(0) == lane0Epoch);
        CHECK(session.allowedMask(1) == 7);
        const auto lane0Survives = run(session, 0, lane0EpochTicket, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(lane0Survives) == 17); // Lane 0 history intact.
    }

    // Failed update preserves the lane's configuration, epoch and history.
    {
        ListenerDelaySession session;
        CHECK(session.configure(0, trusted(1), 31, delayPlan(37), bindings(InputId::HostMic, InputId::HostMic)));
        const auto epoch = session.epoch(0);
        const auto ticket = session.currentTicket(0);
        std::vector<Frame> half(20, Frame{0.0f, 0.0f});
        CHECK(session.process(0, ticket, InputId::HostMic, 1, 3, impulse(20), half));
        // Invalid mask update is refused without clearing epoch/history.
        CHECK(!session.setOpenMask(0, 32));
        CHECK(!session.setOpenMask(2, 31));
        CHECK(!session.beginEpoch(9));
        CHECK(session.epoch(0) == epoch);
        CHECK(session.currentTicket(0) == ticket);
        CHECK(session.openMask(0) == 31 && session.allowedMask(0) == 31);
        const auto tail = run(session, 0, ticket, InputId::HostMic, impulse(64));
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
        const auto ticket = session.currentTicket(0);
        CHECK(ticket.epoch == epoch);
        std::vector<Frame> out(4, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, ticket, InputId::HostMic, 1, 9, impulse(4), out));
        CHECK(out[0].l == 9.0f && out[3].r == 9.0f);
        CHECK(!session.process(0, ticket, InputId::HostMic, 1, 3,
                               impulse(4), std::span<Frame>(out.data(), 3)));
        CHECK(out[0].l == 9.0f && out[3].r == 9.0f);
        // In-place processing also works through the session.
        std::vector<Frame> inplace = impulse(64);
        CHECK(session.process(0, ticket, InputId::HostMic, 1, 3,
                              std::span<const Frame>(inplace.data(), inplace.size()),
                              std::span<Frame>(inplace.data(), inplace.size())));
        CHECK(firstNonzero(inplace) == 37);
        // In-place refusal (excluded source on L2) leaves caller storage untouched.
        CHECK(session.configure(1, trusted(2), 31, delayPlan(37), bindings(InputId::HostMic, InputId::HostMic)));
        const auto lane1Epoch = session.epoch(1);
        const auto lane1Ticket = session.currentTicket(1);
        CHECK(lane1Ticket.epoch == lane1Epoch);
        std::vector<Frame> untrusted = impulse(8);
        const auto snapshot = untrusted;
        CHECK(!session.process(1, lane1Ticket, InputId::PlayerTrack, 1, 3,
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
        const auto ticket = session.currentTicket(0);
        CHECK(ticket.epoch == epoch);

        // Positive: each bound edge accepts its own source and delay.
        const auto hostDry = run(session, 0, ticket, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(hostDry) == 37); // 1->3 carries the hard delay.
        std::vector<Frame> phoneOut(8, Frame{0.0f, 0.0f});
        CHECK(session.process(0, ticket, InputId::PhoneMic, 2, 3, impulse(8), phoneOut));
        CHECK(firstNonzero(phoneOut) == 0); // 2->3 is transparent.

        // Negative: a different allowed source cannot use that edge.
        std::vector<Frame> refused(8, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, ticket, InputId::PhoneMic, 1, 3, impulse(8), refused));
        CHECK(refused[0].l == 9.0f && refused[7].r == 9.0f);
        CHECK(!session.process(0, ticket, InputId::HostMic, 2, 3, impulse(8), refused));
        CHECK(refused[0].l == 9.0f && refused[7].r == 9.0f);
        // Synthetic fake source: valid but unbound TabletMic cannot borrow
        // either edge's identity, history or output slot.
        CHECK(!session.process(0, ticket, InputId::TabletMic, 1, 3, impulse(8), refused));
        CHECK(refused[0].l == 9.0f && refused[7].r == 9.0f);
        CHECK(!session.process(0, ticket, InputId::TabletMic, 2, 3, impulse(8), refused));
        CHECK(refused[0].l == 9.0f && refused[7].r == 9.0f);

        // Refused calls neither write nor drain history: after half-delay on
        // the bound edge, a fake pulse attempt leaves the original tail at 17.
        CHECK(session.beginEpoch(0));
        const auto freshEpoch = session.epoch(0);
        const auto freshTicket = session.currentTicket(0);
        CHECK(freshTicket.epoch == freshEpoch && freshTicket != ticket);
        std::vector<Frame> halfOut(20, Frame{0.0f, 0.0f});
        CHECK(session.process(0, freshTicket, InputId::HostMic, 1, 3, impulse(20), halfOut));
        CHECK(firstNonzero(halfOut) == -1);
        std::vector<Frame> fakeOut(20, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, freshTicket, InputId::TabletMic, 1, 3, impulse(20), fakeOut));
        CHECK(fakeOut[0].l == 9.0f && fakeOut[19].r == 9.0f);
        const auto tail = run(session, 0, freshTicket, InputId::HostMic, impulse(64));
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
        const auto partialTicket = partial.currentTicket(0);
        std::vector<Frame> partialOut(4, Frame{9.0f, 9.0f});
        CHECK(!partial.process(0, partialTicket, InputId::HostMic, 2, 3, impulse(4), partialOut));
        CHECK(partialOut[0].l == 9.0f && partialOut[3].r == 9.0f);

        // Ambiguous or invalid bindings reject configure without disturbing
        // the existing lane's mapping, epoch or history.
        ListenerDelaySession guard;
        CHECK(guard.configure(0, trusted(1), 31, plan37, mixed));
        const auto guardEpoch = guard.epoch(0);
        const auto guardTicket = guard.currentTicket(0);
        std::vector<Frame> guardHalf(20, Frame{0.0f, 0.0f});
        CHECK(guard.process(0, guardTicket, InputId::HostMic, 1, 3, impulse(20), guardHalf));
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
        CHECK(guard.currentTicket(0) == guardTicket);
        const auto guardTail = run(guard, 0, guardTicket, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(guardTail) == 17);
        std::vector<Frame> guardRefused(8, Frame{9.0f, 9.0f});
        CHECK(!guard.process(0, guardTicket, InputId::PhoneMic, 1, 3, impulse(8), guardRefused));
        CHECK(guardRefused[0].l == 9.0f && guardRefused[7].r == 9.0f);
    }

    // Resource-budget prepare failure preserves the target lane's old
    // ticket, configuration and pending history while the other lane stays
    // independent and keeps its own pending tail.
    {
        ListenerDelaySession session;
        CHECK(session.configure(0, trusted(1), 31, delayPlan(37),
                                bindings(InputId::HostMic, InputId::HostMic)));
        CHECK(session.configure(1, trusted(2), 31, delayPlan(11),
                                bindings(InputId::HostMic, InputId::HostMic)));
        const auto ticket0 = session.currentTicket(0);
        const auto ticket1 = session.currentTicket(1);
        const auto epoch0 = session.epoch(0);
        const auto epoch1 = session.epoch(1);
        std::vector<Frame> pending0(20, Frame{0.0f, 0.0f});
        pending0[0] = Frame{1.0f, 0.5f};
        CHECK(session.process(0, ticket0, InputId::HostMic, 1, 3,
                              std::span<const Frame>(pending0.data(), pending0.size()),
                              std::span<Frame>(pending0.data(), pending0.size())));
        CHECK(firstNonzero(pending0) == -1);
        std::vector<Frame> pending1(5, Frame{0.0f, 0.0f});
        pending1[0] = Frame{1.0f, 0.5f};
        CHECK(session.process(1, ticket1, InputId::HostMic, 1, 3,
                              std::span<const Frame>(pending1.data(), pending1.size()),
                              std::span<Frame>(pending1.data(), pending1.size())));
        CHECK(firstNonzero(pending1) == -1);

        // 11 non-zero edges exceed the bank's 10-edge steady budget.
        const auto overBudget = fanPlan(11, 10);
        CHECK(overBudget.ok() && overBudget.compensations().size() == 11);
        CHECK(!session.configure(0, trusted(1), 31, overBudget,
                                 bindJoins(11, InputId::HostMic)));
        CHECK(session.configured(0));
        CHECK(session.epoch(0) == epoch0);
        CHECK(session.currentTicket(0) == ticket0);
        CHECK(session.openMask(0) == 31 && session.allowedMask(0) == 31);
        CHECK(session.configured(1) && session.epoch(1) == epoch1);
        CHECK(session.currentTicket(1) == ticket1);

        const auto tail0 =
            run(session, 0, ticket0, InputId::HostMic, std::vector<Frame>(32, Frame{0.0f, 0.0f}));
        CHECK(firstNonzero(tail0) == 17);
        CHECK(tail0[17].l == 1.0f && tail0[17].r == 0.5f);
        const auto tail1 =
            run(session, 1, ticket1, InputId::HostMic, std::vector<Frame>(64, Frame{0.0f, 0.0f}));
        CHECK(firstNonzero(tail1) == 6);
        CHECK(tail1[6].l == 1.0f && tail1[6].r == 0.5f);
    }

    // Full maxEdges binding validation: a complete sorted/indexed set of
    // 128 unique legal bindings is accepted; max-boundary duplicate,
    // unknown-edge, invalid-source, disallowed-source and oversized sets
    // are rejected without touching the lane's prior ticket/history.
    {
        const auto edges = layerEdges();
        CHECK(edges.size() == LatencyAlignment::maxEdges);
        auto fullPlan = LA::compute(layerNodes(), edges);
        CHECK(fullPlan.ok() && fullPlan.compensations().empty());
        CHECK(fullPlan.maxArrival() == 28);
        std::vector<Binding> all;
        all.reserve(edges.size());
        for (std::size_t i = 0; i < edges.size(); ++i)
            all.push_back({edges[i].from, edges[i].to,
                           static_cast<InputId>(i % listener_provenance::kInputCount)});
        CHECK(all.size() == LatencyAlignment::maxEdges);

        ListenerDelaySession guard;
        CHECK(guard.configure(0, trusted(1), 31, delayPlan(37),
                              bindings(InputId::HostMic, InputId::HostMic)));
        const auto epoch = guard.epoch(0);
        const auto ticket = guard.currentTicket(0);
        std::vector<Frame> half(20, Frame{0.0f, 0.0f});
        half[0] = Frame{1.0f, 0.5f};
        CHECK(guard.process(0, ticket, InputId::HostMic, 1, 3,
                            std::span<const Frame>(half.data(), half.size()),
                            std::span<Frame>(half.data(), half.size())));
        CHECK(firstNonzero(half) == -1);

        auto duplicate = all;
        duplicate.back() = duplicate.front();
        auto unknownEdge = all;
        unknownEdge.back().from = 999999u;
        unknownEdge.back().to = 1000u;
        auto badSource = all;
        badSource.back().source = static_cast<InputId>(99);
        auto tooMany = all;
        tooMany.push_back(all.front());
        CHECK(tooMany.size() > LatencyAlignment::maxEdges);
        CHECK(!guard.configure(0, trusted(1), 31, fullPlan, duplicate));
        CHECK(!guard.configure(0, trusted(1), 31, fullPlan, unknownEdge));
        CHECK(!guard.configure(0, trusted(1), 31, fullPlan, badSource));
        CHECK(!guard.configure(0, trusted(1), 31, fullPlan, tooMany));
        // Allowed mask excluding one bound source rejects the whole set.
        CHECK(!guard.configure(0, trusted(1), 15, fullPlan, all));
        // Missing stateful edge binding still rejects (empty non-zero edge
        // plan has no omission; the delayed plan binds only the zero edge).
        const std::vector<Binding> onlyZero = {{2, 3, InputId::HostMic}};
        CHECK(!guard.configure(0, trusted(1), 31, delayPlan(37), onlyZero));

        CHECK(guard.epoch(0) == epoch && guard.currentTicket(0) == ticket);
        const auto tail = run(guard, 0, ticket, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(tail) == 17); // Prior pending history survived.

        // A legal full-size zero-compensation binding set installs cleanly,
        // advances only this lane and binds its zero edge to its source.
        CHECK(guard.configure(0, trusted(1), 31, fullPlan, all));
        CHECK(guard.epoch(0) == epoch + 1);
        CHECK(guard.currentTicket(0) != ticket);
        const auto fresh = guard.currentTicket(0);
        const auto in = impulse(8);
        std::vector<Frame> out(in.size(), Frame{9.0f, 9.0f});
        CHECK(guard.process(0, fresh, all.front().source,
                            all.front().from, all.front().to, in, out));
        CHECK(equalFrames(out, in));
        std::vector<Frame> refused(8, Frame{9.0f, 9.0f});
        const auto wrongSource = static_cast<InputId>(
            (static_cast<unsigned>(all.front().source) + 1u) %
            listener_provenance::kInputCount);
        CHECK(!guard.process(0, fresh, wrongSource,
                             all.front().from, all.front().to, in, refused));
        CHECK(refused[0].l == 9.0f && refused[7].r == 9.0f);
    }

    // Compound rejected replacements (invalid, moved-from, over-budget)
    // leave both lanes' prior plan, ticket, epoch and pending history
    // untouched; the delayed tails still align with each lane's own plan.
    {
        ListenerDelaySession session;
        CHECK(session.configure(0, trusted(1), 31, delayPlan(37),
                                bindings(InputId::HostMic, InputId::HostMic)));
        CHECK(session.configure(1, trusted(2), 31, delayPlan(11),
                                bindings(InputId::HostMic, InputId::HostMic)));
        const auto ticket0 = session.currentTicket(0);
        const auto ticket1 = session.currentTicket(1);
        const auto epoch0 = session.epoch(0);
        const auto epoch1 = session.epoch(1);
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

        const auto invalid = LA::compute(
            {nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)},
            {{1, 2}, {2, 1}});
        CHECK(!invalid.ok());
        CHECK(!session.configure(0, trusted(1), 31, invalid,
                                 bindings(InputId::HostMic, InputId::HostMic)));

        auto movedSource = delayPlan(10);
        LA::Plan movedDestination(std::move(movedSource));
        CHECK(!movedSource.ok() && movedDestination.ok());
        CHECK(!session.configure(0, trusted(1), 31, movedSource,
                                 bindings(InputId::HostMic, InputId::HostMic)));

        const auto overBudget = fanPlan(11, 10);
        CHECK(overBudget.ok());
        CHECK(!session.configure(0, trusted(1), 31, overBudget,
                                 bindJoins(11, InputId::HostMic)));

        CHECK(session.configured(0) && session.epoch(0) == epoch0);
        CHECK(session.currentTicket(0) == ticket0);
        CHECK(session.openMask(0) == 31 && session.allowedMask(0) == 31);
        CHECK(session.configured(1) && session.epoch(1) == epoch1);
        CHECK(session.currentTicket(1) == ticket1);
        const auto tail0 = run(session, 0, ticket0, InputId::HostMic,
                               std::vector<Frame>(32, Frame{0.0f, 0.0f}));
        CHECK(firstNonzero(tail0) == 17);
        CHECK(tail0[17].l == 1.0f && tail0[17].r == 0.5f);
        const auto tail1 = run(session, 1, ticket1, InputId::HostMic,
                               std::vector<Frame>(64, Frame{0.0f, 0.0f}));
        CHECK(firstNonzero(tail1) == 6);
        CHECK(tail1[6].l == 0.75f && tail1[6].r == -0.25f);
    }

    // Dual-lane end-to-end hard latency against independent per-edge delay
    // references: lane 0 legally reconfigure to a new clock domain and
    // two-join topology while lane 1's new-clock replacement is rejected.
    // Old generation/new lane histories never leak; a legal zero-delay
    // edge refuses foreign-owner/cross-lane tickets and illegal sources.
    {
        ListenerDelaySession session;
        const auto old0 = delayPlan(13);
        const auto old1 = delayPlan(29);
        CHECK(session.configure(0, trusted(1), 31, old0,
                                bindings(InputId::HostMic, InputId::PhoneMic)));
        CHECK(session.configure(1, trusted(2), 31, old1,
                                bindings(InputId::HostMic, InputId::PhoneMic)));
        const auto oldTicket0 = session.currentTicket(0);
        const auto oldTicket1 = session.currentTicket(1);
        const auto oldEpoch0 = session.epoch(0);
        const auto oldEpoch1 = session.epoch(1);

        ReferenceDelay oldRef0(13), ref1(29);
        auto lane0First = std::vector<Frame>(5, Frame{0.0f, 0.0f});
        lane0First[0] = Frame{1.0f, 0.5f};
        std::vector<Frame> lane0FirstOut(5, Frame{9.0f, 9.0f});
        CHECK(session.process(0, oldTicket0, InputId::HostMic, 1, 3,
                              lane0First, lane0FirstOut));
        CHECK(equalFrames(lane0FirstOut, oldRef0.process(lane0First)));
        CHECK(firstNonzero(lane0FirstOut) == -1);
        auto lane1First = std::vector<Frame>(10, Frame{0.0f, 0.0f});
        lane1First[0] = Frame{0.75f, -0.25f};
        std::vector<Frame> lane1FirstOut(10, Frame{9.0f, 9.0f});
        CHECK(session.process(1, oldTicket1, InputId::HostMic, 1, 3,
                              lane1First, lane1FirstOut));
        CHECK(equalFrames(lane1FirstOut, ref1.process(lane1First)));
        CHECK(firstNonzero(lane1FirstOut) == -1);

        // Lane 0: valid replacement in a new clock domain, two joins with
        // two non-zero and two legal zero-compensation edges.
        const auto new0 = LA::compute(
            {ndClock(1, NodeClass::passthrough, 0, 96000, 2),
             ndClock(2, NodeClass::processing, 23, 96000, 2),
             ndClock(3, NodeClass::processing, 7, 96000, 2),
             ndClock(4, NodeClass::passthrough, 0, 96000, 2),
             ndClock(5, NodeClass::passthrough, 0, 96000, 2)},
            {{1, 4}, {2, 4}, {1, 5}, {3, 5}});
        CHECK(new0.ok() && new0.maxArrival() == 23);
        unsigned frames = 0;
        CHECK(new0.compensationFor(1, 4, frames) == LA::Plan::Lookup::legal && frames == 23);
        CHECK(new0.compensationFor(1, 5, frames) == LA::Plan::Lookup::legal && frames == 7);
        CHECK(new0.compensationFor(2, 4, frames) == LA::Plan::Lookup::legal && frames == 0);
        CHECK(new0.compensationFor(3, 5, frames) == LA::Plan::Lookup::legal && frames == 0);
        const std::vector<Binding> newBindings = {
            {1, 4, InputId::HostMic}, {1, 5, InputId::PhoneMic},
            {2, 4, InputId::TabletMic}, {3, 5, InputId::ObsReturn}};
        CHECK(session.configure(0, trusted(1), 31, new0, newBindings));
        const auto newTicket0 = session.currentTicket(0);
        CHECK(newTicket0 != oldTicket0 && session.epoch(0) == oldEpoch0 + 1);
        CHECK(newTicket0.owner == oldTicket0.owner && newTicket0.lane == 0);

        // Retired lane-0 ticket and old edge are refused; the old pending
        // impulse (which would have surfaced at frame 8) cannot leak into
        // the new epoch.
        std::vector<Frame> refused(8, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, oldTicket0, InputId::HostMic, 1, 3,
                               impulse(8), refused));
        CHECK(refused[0].l == 9.0f && refused[7].r == 9.0f);
        CHECK(!session.process(0, newTicket0, InputId::HostMic, 1, 3,
                               impulse(8), refused));
        CHECK(refused[0].l == 9.0f && refused[7].r == 9.0f);
        ReferenceDelay ref0a(23), ref0b(7);
        auto leakCheck = std::vector<Frame>(16, Frame{0.0f, 0.0f});
        std::vector<Frame> leakOut(16, Frame{9.0f, 9.0f});
        CHECK(session.process(0, newTicket0, InputId::HostMic, 1, 4,
                              leakCheck, leakOut));
        CHECK(equalFrames(leakOut, ref0a.process(leakCheck)));
        CHECK(firstNonzero(leakOut) == -1);

        // Lane 1: a new-clock replacement with an excluded source binding
        // is rejected; the old plan, ticket, epoch and pending history stay.
        const auto rejectedPlan = LA::compute(
            {ndClock(1, NodeClass::passthrough, 0, 44100, 7),
             ndClock(2, NodeClass::processing, 17, 44100, 7),
             ndClock(3, NodeClass::passthrough, 0, 44100, 7)},
            {{1, 3}, {2, 3}});
        CHECK(rejectedPlan.ok());
        const std::vector<Binding> rejectedBindings = {
            {1, 3, InputId::PlayerTrack}, {2, 3, InputId::HostMic}};
        CHECK(!session.configure(1, trusted(2), 31, rejectedPlan,
                                 rejectedBindings));
        CHECK(session.configured(1) && session.epoch(1) == oldEpoch1);
        CHECK(session.currentTicket(1) == oldTicket1);
        CHECK(session.openMask(1) == 31 && session.allowedMask(1) == 15);

        // Lane 0 new edge 1->4 (delay 23) first pulse, plus its second
        // join 1->5 (delay 7) interleaved; independent references confirm
        // each edge's history without cross-edge leakage.
        auto a1 = std::vector<Frame>(11, Frame{0.0f, 0.0f});
        a1[0] = Frame{1.0f, 0.5f};
        std::vector<Frame> a1Out(11, Frame{9.0f, 9.0f});
        CHECK(session.process(0, newTicket0, InputId::HostMic, 1, 4, a1, a1Out));
        CHECK(equalFrames(a1Out, ref0a.process(a1)));
        CHECK(firstNonzero(a1Out) == -1);
        auto b1 = std::vector<Frame>(5, Frame{0.0f, 0.0f});
        b1[0] = Frame{-0.75f, 0.25f};
        std::vector<Frame> b1Out(5, Frame{9.0f, 9.0f});
        CHECK(session.process(0, newTicket0, InputId::PhoneMic, 1, 5, b1, b1Out));
        CHECK(equalFrames(b1Out, ref0b.process(b1)));
        CHECK(firstNonzero(b1Out) == -1);
        auto b2 = std::vector<Frame>(12, Frame{0.0f, 0.0f});
        b2[3] = Frame{0.5f, -0.5f};
        std::vector<Frame> b2Out(12, Frame{9.0f, 9.0f});
        CHECK(session.process(0, newTicket0, InputId::PhoneMic, 1, 5, b2, b2Out));
        CHECK(equalFrames(b2Out, ref0b.process(b2)));
        CHECK(firstNonzero(b2Out) == 2);

        // Legal zero-compensation edge 2->4: accepted transparently for
        // its bound source, then refused without publishing for foreign
        // owner/cross-lane tickets and mismatched or unknown sources.
        auto zeroIn = std::vector<Frame>(8, Frame{0.0f, 0.0f});
        zeroIn[2] = Frame{0.75f, -0.5f};
        std::vector<Frame> zeroOut(8, Frame{9.0f, 9.0f});
        CHECK(session.process(0, newTicket0, InputId::TabletMic, 2, 4,
                              zeroIn, zeroOut));
        CHECK(equalFrames(zeroOut, zeroIn));
        ListenerDelaySession foreign;
        CHECK(foreign.configure(0, trusted(1), 31, delayPlan(5),
                                bindings(InputId::HostMic, InputId::HostMic)));
        const auto foreignTicket = foreign.currentTicket(0);
        CHECK(foreignTicket.owner != newTicket0.owner);
        std::vector<Frame> zeroRefused(8, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, foreignTicket, InputId::TabletMic, 2, 4,
                               zeroIn, zeroRefused));
        CHECK(zeroRefused[2].l == 9.0f && zeroRefused[2].r == 9.0f);
        zeroRefused = std::vector<Frame>(8, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, oldTicket1, InputId::TabletMic, 2, 4,
                               zeroIn, zeroRefused));
        CHECK(zeroRefused[2].l == 9.0f && zeroRefused[2].r == 9.0f);
        zeroRefused = std::vector<Frame>(8, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, newTicket0, InputId::HostMic, 2, 4,
                               zeroIn, zeroRefused));
        CHECK(zeroRefused[2].l == 9.0f && zeroRefused[2].r == 9.0f);
        zeroRefused = std::vector<Frame>(8, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, newTicket0, static_cast<InputId>(99), 2, 4,
                               zeroIn, zeroRefused));
        CHECK(zeroRefused[2].l == 9.0f && zeroRefused[2].r == 9.0f);

        // Lane 1 legal zero edge 2->3: accepted only for its bound source;
        // an excluded listener source is still refused with output intact.
        auto lane1Zero = std::vector<Frame>(4, Frame{0.0f, 0.0f});
        lane1Zero[1] = Frame{0.75f, -0.25f};
        std::vector<Frame> lane1ZeroOut(4, Frame{9.0f, 9.0f});
        CHECK(session.process(1, oldTicket1, InputId::PhoneMic, 2, 3,
                              lane1Zero, lane1ZeroOut));
        CHECK(equalFrames(lane1ZeroOut, lane1Zero));
        lane1ZeroOut = std::vector<Frame>(4, Frame{9.0f, 9.0f});
        CHECK(!session.process(1, oldTicket1, InputId::PlayerTrack, 2, 3,
                               lane1Zero, lane1ZeroOut));
        CHECK(lane1ZeroOut[1].l == 9.0f && lane1ZeroOut[1].r == 9.0f);

        // Resume lane 0 edge 1->4 after all interleaved work: the earlier
        // pulse emerges at frame 12 (16 zero warmup/leak check + 11-frame
        // block -> 23-frame delay) and the second join/history did not
        // disturb it; then lane 1's old pending pulse emerges at frame 19.
        auto a2 = std::vector<Frame>(40, Frame{0.0f, 0.0f});
        a2[5] = Frame{-0.5f, 0.25f};
        std::vector<Frame> a2Out(40, Frame{9.0f, 9.0f});
        CHECK(session.process(0, newTicket0, InputId::HostMic, 1, 4, a2, a2Out));
        CHECK(equalFrames(a2Out, ref0a.process(a2)));
        CHECK(firstNonzero(a2Out) == 12);
        CHECK(a2Out[12].l == 1.0f && a2Out[12].r == 0.5f);
        auto lane1Tail = std::vector<Frame>(64, Frame{0.0f, 0.0f});
        std::vector<Frame> lane1TailOut(64, Frame{9.0f, 9.0f});
        CHECK(session.process(1, oldTicket1, InputId::HostMic, 1, 3,
                              lane1Tail, lane1TailOut));
        CHECK(equalFrames(lane1TailOut, ref1.process(lane1Tail)));
        CHECK(firstNonzero(lane1TailOut) == 19);
        CHECK(lane1TailOut[19].l == 0.75f && lane1TailOut[19].r == -0.25f);
    }

    // Owner-bound tickets distinguish independent sessions that share the
    // same lane/epoch, reject stale tickets, and preserve independent
    // synthetic pulses and histories on normal same-owner processing.
    {
        ListenerDelaySession a, b;
        const auto plan37 = delayPlan(37);
        const auto plan11 = delayPlan(11);
        CHECK(a.configure(0, trusted(1), 31, plan37, bindings(InputId::HostMic, InputId::HostMic)));
        CHECK(b.configure(0, trusted(1), 31, plan11, bindings(InputId::HostMic, InputId::HostMic)));
        const auto ticketA = a.currentTicket(0);
        const auto ticketB = b.currentTicket(0);
        CHECK(ticketA.valid() && ticketB.valid());
        CHECK(ticketA.epoch == 1 && ticketB.epoch == 1);
        CHECK(ticketA.lane == 0 && ticketB.lane == 0);
        CHECK(ticketA.owner != 0 && ticketB.owner != 0 && ticketA.owner != ticketB.owner);
        CHECK(ticketA != ticketB);

        // Foreign tickets are refused with output untouched and no history.
        std::vector<Frame> untouched(8, Frame{9.0f, 9.0f});
        CHECK(!a.process(0, ticketB, InputId::HostMic, 1, 3, impulse(8), untouched));
        CHECK(untouched[0].l == 9.0f && untouched[7].r == 9.0f);
        CHECK(!b.process(0, ticketA, InputId::HostMic, 1, 3, impulse(8), untouched));
        CHECK(untouched[0].l == 9.0f && untouched[7].r == 9.0f);

        // Each owner still processes its own distinct pulse and delay.
        const auto outA = run(a, 0, ticketA, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(outA) == 37);
        std::vector<Frame> pulseB(64, Frame{0.0f, 0.0f});
        pulseB[0] = Frame{-0.75f, 0.25f};
        const auto outB = run(b, 0, ticketB, InputId::HostMic, pulseB);
        CHECK(firstNonzero(outB) == 11);
        CHECK(outB[11].l == -0.75f && outB[11].r == 0.25f);

        // Same owner: beginEpoch retires the old ticket and fresh works.
        const auto oldA = a.currentTicket(0);
        CHECK(a.beginEpoch(0));
        const auto freshA = a.currentTicket(0);
        CHECK(freshA != oldA && freshA.owner == oldA.owner &&
              freshA.epoch == oldA.epoch + 1);
        std::vector<Frame> stale(8, Frame{9.0f, 9.0f});
        CHECK(!a.process(0, oldA, InputId::HostMic, 1, 3, impulse(8), stale));
        CHECK(stale[0].l == 9.0f && stale[7].r == 9.0f);
        const auto freshOutA = run(a, 0, freshA, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(freshOutA) == 37);

        // Owner B's history and processing are unaffected by A's reset.
        const auto outBAgain = run(b, 0, ticketB, InputId::HostMic, impulse(64));
        CHECK(firstNonzero(outBAgain) == 11);
    }

    // Dual-lane resource budget reports actual committed ring bytes and the
    // conservative metadata bound separately; the read-only configure
    // estimate exposes totals, replacement peak and target lane without
    // mutating epochs, tickets or pending history.
    {
        ListenerDelaySession session;
        CHECK(session.configure(0, trusted(1), 31, delayPlan(37),
                                bindings(InputId::HostMic, InputId::HostMic)));
        CHECK(session.configure(1, trusted(2), 31, fanPlan(2, 11),
                                bindJoins(2, InputId::HostMic)));
        const std::size_t edgeBytes = LatencyCompensator::storageBytes;
        const auto budget = session.resourceBudget();
        CHECK(budget.lanes[0].nonZeroEdges == 1 &&
              budget.lanes[0].steadyBytes == edgeBytes);
        CHECK(budget.lanes[1].nonZeroEdges == 2 &&
              budget.lanes[1].steadyBytes == 2 * edgeBytes);
        CHECK(budget.totalSteadyBytes == 3 * edgeBytes);
        CHECK(budget.metadataBudgetBytes ==
              ListenerDelaySession::metadataBudgetBytes);
        CHECK(budget.replacementPeakBytes(10 * edgeBytes) ==
              3 * edgeBytes + 10 * edgeBytes +
                  ListenerDelaySession::metadataBudgetBytes);

        const auto ticket0 = session.currentTicket(0);
        const auto ticket1 = session.currentTicket(1);
        const auto epoch0 = session.epoch(0);
        const auto epoch1 = session.epoch(1);
        const auto ten = fanPlan(10, 10);
        const auto estimate = session.estimateConfigure(
            0, trusted(1), 31, ten, bindJoins(10, InputId::HostMic));
        CHECK(estimate.ok() &&
              estimate.problem == ListenerDelaySession::ConfigureProblem::none);
        CHECK(estimate.lane == 0 && estimate.allowedMask == 31);
        CHECK(estimate.laneSteadyBytes == edgeBytes &&
              estimate.otherLaneSteadyBytes == 2 * edgeBytes &&
              estimate.totalSteadyBytes == 3 * edgeBytes);
        CHECK(estimate.bank.ok() && estimate.bank.currentSteadyBytes == edgeBytes &&
              estimate.bank.nextNonZeroEdges == 10 &&
              estimate.bank.nextSteadyBytes == 10 * edgeBytes);
        CHECK(estimate.replacementPeakBytes ==
              3 * edgeBytes + 10 * edgeBytes +
                  ListenerDelaySession::metadataBudgetBytes);
        CHECK(estimate.metadataBudgetBytes ==
              ListenerDelaySession::metadataBudgetBytes);
        CHECK(session.epoch(0) == epoch0 && session.currentTicket(0) == ticket0);
        CHECK(session.epoch(1) == epoch1 && session.currentTicket(1) == ticket1);
    }

    // Budget arithmetic never wraps or underflows, and an estimate is a
    // bounded snapshot rather than an authorization: a saturated candidate
    // cannot report a small peak, an empty target lane reports zero lane
    // bytes with the peer counted as other, and a later lane replacement is
    // re-evaluated from fresh committed state instead of reusing the old
    // snapshot.
    {
        ListenerDelaySession session;
        CHECK(session.configure(0, trusted(1), 31, delayPlan(37),
                                bindings(InputId::HostMic, InputId::HostMic)));
        const auto before = session.resourceBudget();
        constexpr std::size_t kMax = std::numeric_limits<std::size_t>::max();
        CHECK(before.replacementPeakBytes(0) ==
              before.totalSteadyBytes + before.metadataBudgetBytes);
        CHECK(before.replacementPeakBytes(kMax) == kMax);
        CHECK(before.replacementPeakBytes(kMax - before.totalSteadyBytes) == kMax);
        CHECK(before.metadataBudgetBytes ==
              ListenerDelaySession::metadataBudgetBytes);
        CHECK(before.metadataBudgetBytes ==
              LatencyCompensatorBank::metadataBudgetBytes +
                  ListenerDelaySession::controlMetadataBytes);
        CHECK(before.metadataBudgetBytes < kMax / 2); // Constant itself did not wrap.

        // Read-only estimate and budget snapshot perform zero heap
        // allocations even for an over-budget/128-edge-shaped candidate;
        // metadata is a bounded accounting value, never a huge allocation.
        const auto boundedOver = fanPlan(11, 10);
        const auto boundedBindings = bindJoins(11, InputId::HostMic);
        const std::size_t callsBefore = newCalls;
        countNew = true;
        const auto noAllocEstimate = session.estimateConfigure(
            0, trusted(1), 31, boundedOver, boundedBindings);
        const auto noAllocBudget = session.resourceBudget();
        countNew = false;
        CHECK(newCalls == callsBefore);
        CHECK(!noAllocEstimate.ok() &&
              noAllocEstimate.problem ==
                  ListenerDelaySession::ConfigureProblem::bankRejected &&
              noAllocEstimate.bank.problem ==
                  LatencyCompensatorBank::FitProblem::nonzeroEdgesExceeded);
        CHECK(noAllocEstimate.metadataBudgetBytes ==
              noAllocBudget.metadataBudgetBytes);
        CHECK(noAllocEstimate.replacementPeakBytes ==
              noAllocBudget.totalSteadyBytes +
                  noAllocEstimate.bank.nextSteadyBytes +
                  noAllocBudget.metadataBudgetBytes);
        CHECK(noAllocBudget.replacementPeakBytes(kMax) == kMax);
        CHECK(noAllocBudget.replacementPeakBytes(kMax - 1) == kMax);

        const auto emptyOther = session.estimateConfigure(
            1, trusted(2), 31, delayPlan(11),
            bindings(InputId::HostMic, InputId::HostMic));
        CHECK(emptyOther.ok());
        CHECK(emptyOther.laneSteadyBytes == 0);
        CHECK(emptyOther.otherLaneSteadyBytes ==
              LatencyCompensator::storageBytes);
        CHECK(emptyOther.totalSteadyBytes ==
              emptyOther.laneSteadyBytes + emptyOther.otherLaneSteadyBytes);
        CHECK(emptyOther.replacementPeakBytes ==
              emptyOther.totalSteadyBytes +
                  emptyOther.bank.nextSteadyBytes +
                  emptyOther.metadataBudgetBytes);

        const auto ticket0 = session.currentTicket(0);
        const auto epoch0 = session.epoch(0);
        const auto oldEstimate = session.estimateConfigure(
            0, trusted(1), 31, fanPlan(2, 10),
            bindJoins(2, InputId::HostMic));
        CHECK(oldEstimate.ok() &&
              oldEstimate.bank.currentSteadyBytes ==
                  LatencyCompensator::storageBytes);
        CHECK(session.currentTicket(0) == ticket0 && session.epoch(0) == epoch0);

        CHECK(session.configure(0, trusted(1), 31, fanPlan(3, 10),
                                bindJoins(3, InputId::HostMic)));
        const auto freshEstimate = session.estimateConfigure(
            0, trusted(1), 31, fanPlan(2, 10),
            bindJoins(2, InputId::HostMic));
        CHECK(freshEstimate.ok() &&
              freshEstimate.bank.currentSteadyBytes ==
                  3 * LatencyCompensator::storageBytes);
        CHECK(freshEstimate.totalSteadyBytes ==
              3 * LatencyCompensator::storageBytes);
        CHECK(oldEstimate.bank.currentSteadyBytes ==
              LatencyCompensator::storageBytes); // Pure value, never re-read as authority.
        CHECK(session.configure(0, trusted(1), 31, fanPlan(2, 10),
                                bindJoins(2, InputId::HostMic)));
        const auto fresh = session.resourceBudget();
        CHECK(fresh.lanes[0].nonZeroEdges == 2 &&
              fresh.lanes[1].steadyBytes == 0 &&
              fresh.totalSteadyBytes == 2 * LatencyCompensator::storageBytes);
    }


    // Dual-lane maximum/zero budget boundaries, reset plus replacement
    // peak coexistence, and stale estimate snapshots. Both lanes can hold
    // the 10-edge maximum at once; beginEpoch reset frees no rings, so the
    // reported replacement peak is unchanged. An old estimate remains a
    // plain value; real configure decisions and failures re-evaluate fresh
    // committed state and preserve owner, epochs, tickets and lane history.
    {
        const std::size_t edgeBytes = LatencyCompensator::storageBytes;
        const std::size_t metadata = ListenerDelaySession::metadataBudgetBytes;
        constexpr std::size_t kMax = std::numeric_limits<std::size_t>::max();
        ListenerDelaySession session;
        CHECK(session.configure(0, trusted(1), 31, fanPlan(10, 37),
                                bindJoins(10, InputId::HostMic)));
        CHECK(session.configure(1, trusted(2), 31, fanPlan(10, 11),
                                bindJoins(10, InputId::HostMic)));
        const auto ticket0 = session.currentTicket(0);
        const auto ticket1 = session.currentTicket(1);
        const auto epoch0 = session.epoch(0);
        const auto epoch1 = session.epoch(1);
        CHECK(ticket0.valid() && ticket1.valid() &&
              ticket0.owner == ticket1.owner);
        const auto maxBoth = session.resourceBudget();
        CHECK(maxBoth.lanes[0].nonZeroEdges == 10 &&
              maxBoth.lanes[1].nonZeroEdges == 10);
        CHECK(maxBoth.lanes[0].steadyBytes == 10 * edgeBytes &&
              maxBoth.lanes[1].steadyBytes == 10 * edgeBytes);
        CHECK(maxBoth.totalSteadyBytes == 20 * edgeBytes);
        CHECK(maxBoth.metadataBudgetBytes == metadata);
        const std::size_t base = 20 * edgeBytes + metadata;
        CHECK(maxBoth.replacementPeakBytes(0) == base);
        CHECK(maxBoth.replacementPeakBytes(10 * edgeBytes) ==
              base + 10 * edgeBytes);
        CHECK(maxBoth.replacementPeakBytes(kMax - base) == kMax);
        CHECK(maxBoth.replacementPeakBytes(kMax - base - 1) == kMax - 1);
        CHECK(maxBoth.replacementPeakBytes(kMax) == kMax);

        // Pending history on both max lanes; reset only lane 0 and verify
        // lane 1's history and both resource totals survive that reset.
        std::vector<Frame> pending0(20, Frame{0.0f, 0.0f});
        pending0[0] = Frame{1.0f, 0.5f};
        CHECK(session.process(0, ticket0, InputId::HostMic, 1, 12,
                              std::span<const Frame>(pending0.data(), pending0.size()),
                              std::span<Frame>(pending0.data(), pending0.size())));
        CHECK(firstNonzero(pending0) == -1);
        std::vector<Frame> pending1(5, Frame{0.0f, 0.0f});
        pending1[0] = Frame{0.75f, -0.25f};
        CHECK(session.process(1, ticket1, InputId::HostMic, 1, 12,
                              std::span<const Frame>(pending1.data(), pending1.size()),
                              std::span<Frame>(pending1.data(), pending1.size())));
        CHECK(firstNonzero(pending1) == -1);
        CHECK(session.beginEpoch(0));
        const auto reset0 = session.currentTicket(0);
        CHECK(reset0.valid() && reset0 != ticket0 &&
              reset0.owner == ticket0.owner &&
              session.epoch(0) == epoch0 + 1);
        CHECK(session.epoch(1) == epoch1 &&
              session.currentTicket(1) == ticket1);
        const auto afterReset = session.resourceBudget();
        CHECK(afterReset.lanes[0].nonZeroEdges == 10 &&
              afterReset.lanes[1].nonZeroEdges == 10 &&
              afterReset.totalSteadyBytes == 20 * edgeBytes);
        CHECK(afterReset.replacementPeakBytes(10 * edgeBytes) ==
              base + 10 * edgeBytes);
        std::vector<Frame> stale0(8, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, ticket0, InputId::HostMic, 1, 12,
                               impulse(8), stale0));
        CHECK(stale0[0].l == 9.0f && stale0[7].r == 9.0f);

        // Estimate zero/max replacements for the reset lane from the same
        // dual-max committed budget without changing state.
        const auto zeroCandidate = fanPlan(0, 10);
        CHECK(zeroCandidate.ok() && zeroCandidate.compensations().empty());
        const auto zeroEstimate = session.estimateConfigure(
            0, trusted(1), 31, zeroCandidate, bindJoins(0, InputId::HostMic));
        CHECK(zeroEstimate.ok() &&
              zeroEstimate.laneSteadyBytes == 10 * edgeBytes &&
              zeroEstimate.otherLaneSteadyBytes == 10 * edgeBytes &&
              zeroEstimate.totalSteadyBytes == 20 * edgeBytes);
        CHECK(zeroEstimate.bank.nextNonZeroEdges == 0 &&
              zeroEstimate.bank.nextSteadyBytes == 0 &&
              zeroEstimate.replacementPeakBytes == base);
        const auto maxEstimate = session.estimateConfigure(
            0, trusted(1), 31, fanPlan(10, 10),
            bindJoins(10, InputId::HostMic));
        CHECK(maxEstimate.ok() &&
              maxEstimate.laneSteadyBytes == 10 * edgeBytes &&
              maxEstimate.otherLaneSteadyBytes == 10 * edgeBytes &&
              maxEstimate.totalSteadyBytes == 20 * edgeBytes);
        CHECK(maxEstimate.bank.nextNonZeroEdges == 10 &&
              maxEstimate.bank.nextSteadyBytes == 10 * edgeBytes &&
              maxEstimate.replacementPeakBytes == base + 10 * edgeBytes);
        CHECK(session.currentTicket(0) == reset0 &&
              session.currentTicket(1) == ticket1);

        // Peer pending tail survives lane 0's reset/reads untouched.
        std::vector<Frame> tail1(64, Frame{0.0f, 0.0f});
        std::vector<Frame> tail1Out(64, Frame{0.0f, 0.0f});
        CHECK(session.process(1, ticket1, InputId::HostMic, 1, 12,
                              tail1, tail1Out));
        CHECK(firstNonzero(tail1Out) == 6);
        CHECK(tail1Out[6].l == 0.75f && tail1Out[6].r == -0.25f);

        // Reset lane 0 has no old tail. Install the zero-edge plan: committed
        // bytes drop only for lane 0, then a max replacement fits again.
        auto zeroLane = std::vector<Frame>(64, Frame{0.0f, 0.0f});
        std::vector<Frame> zeroLaneOut(64, Frame{0.0f, 0.0f});
        CHECK(session.process(0, reset0, InputId::HostMic, 1, 12,
                              zeroLane, zeroLaneOut));
        CHECK(firstNonzero(zeroLaneOut) == -1);
        CHECK(session.configure(0, trusted(1), 31, zeroCandidate,
                                bindJoins(0, InputId::HostMic)));
        const auto zeroTicket = session.currentTicket(0);
        CHECK(zeroTicket.valid() && zeroTicket != reset0 &&
              session.epoch(0) == epoch0 + 2);
        const auto afterZero = session.resourceBudget();
        CHECK(afterZero.lanes[0].nonZeroEdges == 0 &&
              afterZero.lanes[0].steadyBytes == 0 &&
              afterZero.lanes[1].nonZeroEdges == 10 &&
              afterZero.lanes[1].steadyBytes == 10 * edgeBytes &&
              afterZero.totalSteadyBytes == 10 * edgeBytes);
        CHECK(afterZero.replacementPeakBytes(10 * edgeBytes) ==
              10 * edgeBytes + 10 * edgeBytes + metadata);

        // The earlier max estimate is a stale plain snapshot; a fresh
        // estimate reports the lower committed lane bytes. Real configure
        // re-evaluates fresh state and never reuses the old snapshot.
        CHECK(maxEstimate.laneSteadyBytes == 10 * edgeBytes &&
              maxEstimate.totalSteadyBytes == 20 * edgeBytes);
        const auto freshMaxEstimate = session.estimateConfigure(
            0, trusted(1), 31, fanPlan(10, 37),
            bindJoins(10, InputId::HostMic));
        CHECK(freshMaxEstimate.ok() &&
              freshMaxEstimate.laneSteadyBytes == 0 &&
              freshMaxEstimate.otherLaneSteadyBytes == 10 * edgeBytes &&
              freshMaxEstimate.totalSteadyBytes == 10 * edgeBytes &&
              freshMaxEstimate.replacementPeakBytes ==
                  20 * edgeBytes + metadata);
        CHECK(session.configure(0, trusted(1), 31, fanPlan(10, 37),
                                bindJoins(10, InputId::HostMic)));
        const auto maxTicket = session.currentTicket(0);
        CHECK(maxTicket.valid() && maxTicket != zeroTicket &&
              session.epoch(0) == epoch0 + 3);
        CHECK(session.resourceBudget().totalSteadyBytes == 20 * edgeBytes);

        // Over-budget rejection at the dual-max boundary keeps both lanes'
        // tickets, epochs, resources and fresh pending histories; owner id
        // and generations are not consumed by estimate or failed prepare.
        std::vector<Frame> fresh0(10, Frame{0.0f, 0.0f});
        fresh0[0] = Frame{1.0f, 0.5f};
        CHECK(session.process(0, maxTicket, InputId::HostMic, 1, 12,
                              std::span<const Frame>(fresh0.data(), fresh0.size()),
                              std::span<Frame>(fresh0.data(), fresh0.size())));
        std::vector<Frame> fresh1(5, Frame{0.0f, 0.0f});
        fresh1[0] = Frame{0.75f, -0.25f};
        CHECK(session.process(1, ticket1, InputId::HostMic, 1, 12,
                              std::span<const Frame>(fresh1.data(), fresh1.size()),
                              std::span<Frame>(fresh1.data(), fresh1.size())));
        const auto over = session.estimateConfigure(
            0, trusted(1), 31, fanPlan(11, 10),
            bindJoins(11, InputId::HostMic));
        CHECK(!over.ok() &&
              over.problem ==
                  ListenerDelaySession::ConfigureProblem::bankRejected &&
              over.bank.problem ==
                  LatencyCompensatorBank::FitProblem::nonzeroEdgesExceeded &&
              over.replacementPeakBytes ==
                  20 * edgeBytes + 11 * edgeBytes + metadata);
        CHECK(!session.configure(0, trusted(1), 31, fanPlan(11, 10),
                                 bindJoins(11, InputId::HostMic)));
        CHECK(session.configured(0) && session.epoch(0) == epoch0 + 3 &&
              session.currentTicket(0) == maxTicket);
        CHECK(session.configured(1) && session.epoch(1) == epoch1 &&
              session.currentTicket(1) == ticket1);
        const auto afterOver = session.resourceBudget();
        CHECK(afterOver.totalSteadyBytes == 20 * edgeBytes &&
              afterOver.lanes[0].nonZeroEdges == 10 &&
              afterOver.lanes[1].nonZeroEdges == 10);
        auto tail0 = std::vector<Frame>(32, Frame{0.0f, 0.0f});
        std::vector<Frame> tail0Out(32, Frame{0.0f, 0.0f});
        CHECK(session.process(0, maxTicket, InputId::HostMic, 1, 12,
                              tail0, tail0Out));
        CHECK(firstNonzero(tail0Out) == 27); // 37 - 10 pending frames.
        CHECK(tail0Out[27].l == 1.0f && tail0Out[27].r == 0.5f);
        auto tail1b = std::vector<Frame>(32, Frame{0.0f, 0.0f});
        std::vector<Frame> tail1bOut(32, Frame{0.0f, 0.0f});
        CHECK(session.process(1, ticket1, InputId::HostMic, 1, 12,
                              tail1b, tail1bOut));
        CHECK(firstNonzero(tail1bOut) == 6); // 11 - 5 pending frames.
        CHECK(tail1bOut[6].l == 0.75f && tail1bOut[6].r == -0.25f);
    }

    // Read-only estimate/prepare consistency with an existing different old
    // lane across 0/1/10/11 non-zero edges and failed/invalid/moved-from
    // candidates. Query and failure never alter either lane's ticket/history;
    // a successful lane 0 replacement also leaves lane 1's pending pulse
    // untouched, and the session total reflects both committed lanes.
    {
        ListenerDelaySession session;
        const auto old0 = fanPlan(2, 37); // 2 non-zero edges: 1->4, 1->5.
        const auto old1 = delayPlan(11);  // 1 non-zero edge: 1->3.
        CHECK(session.configure(0, trusted(1), 31, old0,
                                bindJoins(2, InputId::HostMic)));
        CHECK(session.configure(1, trusted(2), 31, old1,
                                bindings(InputId::HostMic, InputId::HostMic)));
        const auto ticket0 = session.currentTicket(0);
        const auto ticket1 = session.currentTicket(1);
        const auto epoch0 = session.epoch(0);
        const auto epoch1 = session.epoch(1);
        CHECK(ticket0.valid() && ticket1.valid());
        std::vector<Frame> pending0(20, Frame{0.0f, 0.0f});
        pending0[0] = Frame{1.0f, 0.5f};
        CHECK(session.process(0, ticket0, InputId::HostMic, 1, 4,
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
        CHECK(before.lanes[0].nonZeroEdges == 2 &&
              before.lanes[0].steadyBytes == 2 * edgeBytes);
        CHECK(before.lanes[1].nonZeroEdges == 1 &&
              before.lanes[1].steadyBytes == edgeBytes);
        CHECK(before.totalSteadyBytes == 3 * edgeBytes);

        for (const unsigned edges : {0u, 1u, 10u, 11u}) {
            const LA::Plan plan =
                fanPlan(edges, edges == 1u ? 37u : 10u);
            const auto candidateBindings =
                bindJoins(edges, InputId::HostMic);
            const auto estimate = session.estimateConfigure(
                0, trusted(1), 31, plan, candidateBindings);
            const bool expectedFit = edges <= 10;
            CHECK(estimate.ok() == expectedFit);
            CHECK(estimate.lane == 0 &&
                  estimate.totalSteadyBytes == 3 * edgeBytes);
            CHECK(estimate.laneSteadyBytes == 2 * edgeBytes &&
                  estimate.otherLaneSteadyBytes == edgeBytes);
            CHECK(estimate.bank.nextNonZeroEdges == edges &&
                  estimate.bank.ok() == expectedFit);
            if (edges == 11u)
                CHECK(estimate.problem ==
                          ListenerDelaySession::ConfigureProblem::bankRejected &&
                      estimate.bank.problem ==
                          LatencyCompensatorBank::FitProblem::nonzeroEdgesExceeded);
            CHECK(estimate.replacementPeakBytes ==
                  3 * edgeBytes + edges * edgeBytes +
                      ListenerDelaySession::metadataBudgetBytes);
            CHECK(session.epoch(0) == epoch0 &&
                  session.currentTicket(0) == ticket0);
            CHECK(session.epoch(1) == epoch1 &&
                  session.currentTicket(1) == ticket1);
            CHECK(session.openMask(0) == 31 && session.allowedMask(0) == 31);
            if (edges == 11u) {
                CHECK(!session.configure(0, trusted(1), 31, plan,
                                         candidateBindings));
                CHECK(session.epoch(0) == epoch0 &&
                      session.currentTicket(0) == ticket0);
                CHECK(session.epoch(1) == epoch1 &&
                      session.currentTicket(1) == ticket1);
            }
        }

        const auto invalid = LA::compute(
            {nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)},
            {{1, 2}, {2, 1}});
        const auto invalidEstimate = session.estimateConfigure(
            0, trusted(1), 31, invalid,
            bindings(InputId::HostMic, InputId::HostMic));
        CHECK(invalidEstimate.problem ==
              ListenerDelaySession::ConfigureProblem::invalidPlan);
        CHECK(!session.configure(0, trusted(1), 31, invalid,
                                 bindings(InputId::HostMic, InputId::HostMic)));
        auto movedSource = delayPlan(10);
        LA::Plan movedDestination(std::move(movedSource));
        const auto movedEstimate = session.estimateConfigure(
            1, trusted(2), 31, movedSource,
            bindings(InputId::HostMic, InputId::HostMic));
        CHECK(movedEstimate.problem ==
              ListenerDelaySession::ConfigureProblem::invalidPlan);
        CHECK(!session.configure(1, trusted(2), 31, movedSource,
                                 bindings(InputId::HostMic, InputId::HostMic)));
        CHECK(session.epoch(0) == epoch0 && session.currentTicket(0) == ticket0);
        CHECK(session.epoch(1) == epoch1 && session.currentTicket(1) == ticket1);
        CHECK(session.resourceBudget().totalSteadyBytes == 3 * edgeBytes);

        // Both lanes' pending histories survived every read-only query and
        // rejected candidate.
        auto tail0 = std::vector<Frame>(32, Frame{0.0f, 0.0f});
        std::vector<Frame> tail0Out(32, Frame{0.0f, 0.0f});
        CHECK(session.process(0, ticket0, InputId::HostMic, 1, 4,
                              tail0, tail0Out));
        CHECK(firstNonzero(tail0Out) == 17);
        CHECK(tail0Out[17].l == 1.0f && tail0Out[17].r == 0.5f);
        auto tail1 = std::vector<Frame>(64, Frame{0.0f, 0.0f});
        std::vector<Frame> tail1Out(64, Frame{0.0f, 0.0f});
        CHECK(session.process(1, ticket1, InputId::HostMic, 1, 3,
                              tail1, tail1Out));
        CHECK(firstNonzero(tail1Out) == 6);
        CHECK(tail1Out[6].l == 0.75f && tail1Out[6].r == -0.25f);

        // Stage fresh pending history on lane 1, then successfully replace
        // lane 0 with 10 non-zero edges; only lane 0 advances/clears while
        // lane 1's ticket/history stay intact.
        std::vector<Frame> lane1Pending(5, Frame{0.0f, 0.0f});
        lane1Pending[0] = Frame{-0.75f, 0.25f};
        CHECK(session.process(1, ticket1, InputId::HostMic, 1, 3,
                              std::span<const Frame>(lane1Pending.data(),
                                                     lane1Pending.size()),
                              std::span<Frame>(lane1Pending.data(),
                                               lane1Pending.size())));
        CHECK(firstNonzero(lane1Pending) == -1);
        const auto ten = fanPlan(10, 10);
        const auto fitTen = session.estimateConfigure(
            0, trusted(1), 31, ten, bindJoins(10, InputId::HostMic));
        CHECK(fitTen.ok() && fitTen.lane == 0 &&
              fitTen.totalSteadyBytes == 3 * edgeBytes &&
              fitTen.replacementPeakBytes ==
                  13 * edgeBytes +
                      ListenerDelaySession::metadataBudgetBytes);
        CHECK(session.configure(0, trusted(1), 31, ten,
                                bindJoins(10, InputId::HostMic)));
        const auto newTicket0 = session.currentTicket(0);
        CHECK(newTicket0.valid() && newTicket0 != ticket0 &&
              session.epoch(0) == epoch0 + 1);
        CHECK(session.epoch(1) == epoch1 &&
              session.currentTicket(1) == ticket1);
        const auto after = session.resourceBudget();
        CHECK(after.lanes[0].nonZeroEdges == 10 &&
              after.lanes[0].steadyBytes == 10 * edgeBytes);
        CHECK(after.lanes[1].nonZeroEdges == 1 &&
              after.lanes[1].steadyBytes == edgeBytes);
        CHECK(after.totalSteadyBytes == 11 * edgeBytes);

        auto lane1Tail = std::vector<Frame>(64, Frame{0.0f, 0.0f});
        std::vector<Frame> lane1TailOut(64, Frame{0.0f, 0.0f});
        CHECK(session.process(1, ticket1, InputId::HostMic, 1, 3,
                              lane1Tail, lane1TailOut));
        CHECK(firstNonzero(lane1TailOut) == 6);
        CHECK(lane1TailOut[6].l == -0.75f && lane1TailOut[6].r == 0.25f);
        auto lane0Fresh = std::vector<Frame>(64, Frame{0.0f, 0.0f});
        lane0Fresh[0] = Frame{1.0f, 0.5f};
        std::vector<Frame> lane0FreshOut(64, Frame{0.0f, 0.0f});
        CHECK(session.process(0, newTicket0, InputId::HostMic, 1, 12,
                              lane0Fresh, lane0FreshOut));
        CHECK(firstNonzero(lane0FreshOut) == 10);
        std::vector<Frame> stale(8, Frame{9.0f, 9.0f});
        CHECK(!session.process(0, ticket0, InputId::HostMic, 1, 4,
                               impulse(8), stale));
        CHECK(stale[0].l == 9.0f && stale[7].r == 9.0f);
    }

    // 64-node / 128-edge topology estimate/prepare cross-check with zero
    // and near-maximum delay allocations at the strict 10-edge budget:
    // 0 and 10 non-zero edges fit; 16 exceed the budget. The logical
    // estimate reports the large candidate byte counts without allocating
    // them, the real outcome matches the estimate, a failed replacement
    // preserves both lanes' tickets/epochs/pending history, a successful
    // replacement clears only its lane and keeps the peer's pending tail,
    // and the installed near-max delay emits at exactly frame 48000.
    {
        for (const unsigned mixed : {0u, 10u, 16u}) {
            const auto topo = largeTopologyNodesEdges(mixed);
            CHECK(topo.nodes.size() == LatencyAlignment::maxNodes);
            CHECK(topo.edges.size() == LatencyAlignment::maxEdges);
            const auto plan = LA::compute(topo.nodes, topo.edges);
            CHECK(plan.ok());
            CHECK(plan.maxArrival() == 48000);
            CHECK(plan.compensations().size() == mixed);
            bool sawMax = false, sawNearMax = false, sawZero = false;
            for (const auto& c : plan.compensations()) {
                CHECK(c.frames != 0);
                sawMax = sawMax || c.frames == 48000;
                sawNearMax = sawNearMax || c.frames == 47999;
            }
            for (const auto& e : topo.edges) {
                unsigned frames = 999;
                if (plan.compensationFor(e.from, e.to, frames) ==
                        LA::Plan::Lookup::legal &&
                    frames == 0)
                    sawZero = true;
            }
            CHECK(sawZero);
            if (mixed >= 1) CHECK(sawMax);
            if (mixed >= 2) CHECK(sawNearMax);

            const auto candidates = bindAllEdges(topo.edges);
            ListenerDelaySession session;
            CHECK(session.configure(0, trusted(1), 31, delayPlan(37),
                                    bindings(InputId::HostMic, InputId::HostMic)));
            CHECK(session.configure(1, trusted(2), 31, delayPlan(11),
                                    bindings(InputId::HostMic, InputId::HostMic)));
            const auto ticket0 = session.currentTicket(0);
            const auto ticket1 = session.currentTicket(1);
            const auto epoch0 = session.epoch(0);
            const auto epoch1 = session.epoch(1);
            std::vector<Frame> pending0(20, Frame{0.0f, 0.0f});
            pending0[0] = Frame{1.0f, 0.5f};
            CHECK(session.process(0, ticket0, InputId::HostMic, 1, 3,
                                  std::span<const Frame>(pending0.data(), pending0.size()),
                                  std::span<Frame>(pending0.data(), pending0.size())));
            std::vector<Frame> pending1(5, Frame{0.0f, 0.0f});
            pending1[0] = Frame{0.75f, -0.25f};
            CHECK(session.process(1, ticket1, InputId::HostMic, 1, 3,
                                  std::span<const Frame>(pending1.data(), pending1.size()),
                                  std::span<Frame>(pending1.data(), pending1.size())));
            CHECK(firstNonzero(pending0) == -1 && firstNonzero(pending1) == -1);

            const std::size_t edgeBytes = LatencyCompensator::storageBytes;
            const auto estimate = session.estimateConfigure(
                0, trusted(1), 31, plan, candidates);
            const bool fits = mixed <= LatencyCompensatorBank::maxNonZeroEdges;
            CHECK(estimate.ok() == fits);
            CHECK(estimate.problem ==
                  (fits ? ListenerDelaySession::ConfigureProblem::none
                        : ListenerDelaySession::ConfigureProblem::bankRejected));
            CHECK(estimate.bank.ok() == fits);
            CHECK(estimate.bank.currentSteadyBytes == edgeBytes);
            CHECK(estimate.bank.nextNonZeroEdges == mixed);
            CHECK(estimate.bank.nextSteadyBytes == mixed * edgeBytes);
            CHECK(estimate.bank.peakBytes ==
                  (1 + mixed) * edgeBytes +
                      LatencyCompensatorBank::metadataBudgetBytes);
            if (!fits)
                CHECK(estimate.bank.problem ==
                      LatencyCompensatorBank::FitProblem::nonzeroEdgesExceeded);
            CHECK(estimate.laneSteadyBytes == edgeBytes);
            CHECK(estimate.otherLaneSteadyBytes == edgeBytes);
            CHECK(estimate.totalSteadyBytes == 2 * edgeBytes);
            CHECK(estimate.replacementPeakBytes ==
                  (2 + mixed) * edgeBytes +
                      ListenerDelaySession::metadataBudgetBytes);
            CHECK(session.epoch(0) == epoch0 &&
                  session.currentTicket(0) == ticket0);
            CHECK(session.epoch(1) == epoch1 &&
                  session.currentTicket(1) == ticket1);
            CHECK(session.resourceBudget().totalSteadyBytes == 2 * edgeBytes);

            const bool installed = session.configure(
                0, trusted(1), 31, plan, candidates);
            CHECK(installed == fits);
            if (!fits) {
                CHECK(session.epoch(0) == epoch0 &&
                      session.currentTicket(0) == ticket0);
                CHECK(session.epoch(1) == epoch1 &&
                      session.currentTicket(1) == ticket1);
                CHECK(session.resourceBudget().totalSteadyBytes == 2 * edgeBytes);
                auto tail0 = std::vector<Frame>(32, Frame{0.0f, 0.0f});
                std::vector<Frame> tail0Out(32, Frame{0.0f, 0.0f});
                CHECK(session.process(0, ticket0, InputId::HostMic, 1, 3,
                                      tail0, tail0Out));
                CHECK(firstNonzero(tail0Out) == 17 &&
                      tail0Out[17].l == 1.0f && tail0Out[17].r == 0.5f);
                auto tail1 = std::vector<Frame>(64, Frame{0.0f, 0.0f});
                std::vector<Frame> tail1Out(64, Frame{0.0f, 0.0f});
                CHECK(session.process(1, ticket1, InputId::HostMic, 1, 3,
                                      tail1, tail1Out));
                CHECK(firstNonzero(tail1Out) == 6 &&
                      tail1Out[6].l == 0.75f && tail1Out[6].r == -0.25f);
                continue;
            }

            const auto freshTicket0 = session.currentTicket(0);
            CHECK(freshTicket0.valid() && freshTicket0 != ticket0 &&
                  session.epoch(0) == epoch0 + 1);
            CHECK(session.epoch(1) == epoch1 &&
                  session.currentTicket(1) == ticket1);
            const auto after = session.resourceBudget();
            CHECK(after.lanes[0].nonZeroEdges == mixed &&
                  after.lanes[0].steadyBytes == mixed * edgeBytes);
            CHECK(after.lanes[1].nonZeroEdges == 1 &&
                  after.lanes[1].steadyBytes == edgeBytes);
            CHECK(after.totalSteadyBytes == (mixed + 1) * edgeBytes);

            // Retired lane-0 ticket and old edge are refused.
            std::vector<Frame> refused(8, Frame{9.0f, 9.0f});
            CHECK(!session.process(0, ticket0, InputId::HostMic, 1, 3,
                                   impulse(8), refused));
            CHECK(refused[0].l == 9.0f && refused[7].r == 9.0f);
            // Peer lane-1 pending tail still surfaces exactly at frame 6.
            auto tail1 = std::vector<Frame>(64, Frame{0.0f, 0.0f});
            std::vector<Frame> tail1Out(64, Frame{0.0f, 0.0f});
            CHECK(session.process(1, ticket1, InputId::HostMic, 1, 3,
                                  tail1, tail1Out));
            CHECK(firstNonzero(tail1Out) == 6 &&
                  tail1Out[6].l == 0.75f && tail1Out[6].r == -0.25f);

            if (mixed == 10) {
                // Legal zero-compensation large-topology edge is
                // transparent for its bound source.
                auto zeroIn = impulse(8);
                std::vector<Frame> zeroOut(8, Frame{9.0f, 9.0f});
                CHECK(session.process(0, freshTicket0,
                                      candidates[96].source,
                                      candidates[96].from, candidates[96].to,
                                      zeroIn, zeroOut));
                CHECK(equalFrames(zeroOut, zeroIn));
                // Installed near-maximum delayed edge emits at 48000 and
                // uses no stale old-lane history.
                LA::Edge delayed{};
                Binding delayedBinding{};
                for (std::size_t i = 0; i < topo.edges.size(); ++i) {
                    unsigned frames = 0;
                    if (plan.compensationFor(topo.edges[i].from, topo.edges[i].to,
                                             frames) == LA::Plan::Lookup::legal &&
                        frames == 48000) {
                        delayed = topo.edges[i];
                        delayedBinding = candidates[i];
                        break;
                    }
                }
                CHECK(delayed.from != delayed.to);
                auto bigIn = impulse(48001);
                std::vector<Frame> bigOut(48001, Frame{0.0f, 0.0f});
                CHECK(session.process(0, freshTicket0, delayedBinding.source,
                                      delayed.from, delayed.to, bigIn, bigOut));
                CHECK(firstNonzero(bigOut) == 48000);
                CHECK(bigOut[48000].l == 1.0f && bigOut[48000].r == 0.5f);
            }
        }
    }

    // Unsupported clock is a distinct code and leaves the raw lane's valid
    // control, ticket, epoch and pending delay history untouched.
    {
        ListenerDelaySession session;
        CHECK(session.configure(0, trusted(1), 31, delayPlan(37),
                                bindings(InputId::HostMic, InputId::HostMic)));
        const auto ticket = session.currentTicket(0);
        const auto epoch = session.epoch(0);
        std::vector<Frame> pending(20, Frame{0.0f, 0.0f});
        pending[0] = Frame{1.0f, 0.5f};
        CHECK(session.process(0, ticket, InputId::HostMic, 1, 3,
                              std::span<const Frame>(pending.data(), pending.size()),
                              std::span<Frame>(pending.data(), pending.size())));
        CHECK(firstNonzero(pending) == -1);
        const auto mismatch = LA::compute(
            {ndClock(1, NodeClass::passthrough, 0, 48000, 1),
             ndClock(2, NodeClass::passthrough, 0, 44100, 1)},
            {{1, 2}});
        CHECK(!mismatch.ok() && mismatch.problem() == LA::Problem::clockMismatch);
        const auto estimate = session.estimateConfigure(
            0, trusted(1), 31, mismatch,
            bindings(InputId::HostMic, InputId::HostMic));
        CHECK(!estimate.ok() &&
              estimate.problem ==
                  ListenerDelaySession::ConfigureProblem::unsupportedClock &&
              estimate.bank.problem ==
                  LatencyCompensatorBank::FitProblem::invalidPlan);
        CHECK(!session.configure(0, trusted(1), 31, mismatch,
                                 bindings(InputId::HostMic, InputId::HostMic)));
        CHECK(session.configured(0) &&
              session.currentTicket(0) == ticket && session.epoch(0) == epoch);
        auto tail = std::vector<Frame>(32, Frame{0.0f, 0.0f});
        std::vector<Frame> tailOut(32, Frame{0.0f, 0.0f});
        CHECK(session.process(0, ticket, InputId::HostMic, 1, 3, tail, tailOut));
        CHECK(firstNonzero(tailOut) == 17);
        CHECK(tailOut[17].l == 1.0f && tailOut[17].r == 0.5f);
    }

    if (failures) { std::cerr << failures << " check(s) failed\n"; return 1; }
    std::cout << "listener_delay_session_tests: ok\n";
    return 0;
}
