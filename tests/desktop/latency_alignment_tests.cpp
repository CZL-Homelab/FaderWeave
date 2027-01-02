// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic, device-free checks for fw::LatencyAlignment.
// Real bounded float buffers: an impulse is shifted sample-by-sample and
// branch buffers are accumulated at the join. CHECK (not assert) so the
// tests still run and fail under -DNDEBUG / Release.
#include "audio/latency_alignment.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <limits>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

using namespace fw;
using LA = LatencyAlignment;
using Node = LA::Node;
using NodeClass = LA::NodeClass;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { ++failures; \
    std::cerr << __FILE__ << ':' << __LINE__ << ": CHECK failed: " #cond "\n"; } } while (0)

static Node nd(unsigned id, NodeClass k, unsigned proc = 0, unsigned creative = 0,
               unsigned rate = 48000, unsigned domain = 1, bool bypass = false) {
    return Node{id, k, LA::Clock{rate, domain}, proc, creative, bypass};
}
static unsigned findComp(const LA::Plan& p, unsigned from, unsigned to) {
    unsigned frames = 0;
    CHECK(p.compensationFor(from, to, frames) == LA::Plan::Lookup::legal);
    return frames;
}

// Bounded impulse buffer. delay is applied by physically shifting the
// buffer one sample at a time; delays outside the buffer are a test error.
constexpr std::size_t kBuf = 256;
static std::array<float, kBuf> renderImpulse(unsigned delay) {
    std::array<float, kBuf> buf{};
    CHECK(delay < kBuf);
    if (delay >= kBuf) return buf;
    buf[0] = 1.0f;
    for (unsigned s = 0; s < delay; ++s) {
        for (std::size_t i = kBuf - 1; i > 0; --i) buf[i] = buf[i - 1];
        buf[0] = 0.0f;
    }
    return buf;
}
static std::array<float, kBuf> addBuffers(const std::array<float, kBuf>& a,
                                          const std::array<float, kBuf>& b) {
    std::array<float, kBuf> out{};
    for (std::size_t i = 0; i < kBuf; ++i) out[i] = a[i] + b[i];
    return out;
}
// First (and, for aligned joins, only) nonzero position; -1 if silent.
static long firstNonzero(const std::array<float, kBuf>& buf) {
    for (std::size_t i = 0; i < kBuf; ++i) if (std::fabs(buf[i]) > 0.5f) return static_cast<long>(i);
    return -1;
}
static std::size_t nonzeroCount(const std::array<float, kBuf>& buf) {
    std::size_t n = 0;
    for (const auto v : buf) if (std::fabs(v) > 0.5f) ++n;
    return n;
}
// Render one branch: hard latency then the plan compensation for its edge.
static std::array<float, kBuf> branch(const LA::Plan& p, unsigned from, unsigned to, unsigned hard) {
    return renderImpulse(hard + findComp(p, from, to));
}
// Independent O(n^2 * edges) reference: linear node lookup and full edge
// rescans, matching the direct definition of arrival and compensation.
struct RefPlan {
    bool ok = false;
    std::vector<unsigned> arrival;
    std::vector<LA::Compensation> compensations;
    unsigned maxArrival = 0;
};
static RefPlan referencePlan(const std::vector<Node>& nodes,
                             const std::vector<LA::Edge>& edges) {
    RefPlan out;
    const auto indexOf = [&](unsigned id) -> std::size_t {
        for (std::size_t i = 0; i < nodes.size(); ++i) if (nodes[i].id == id) return i;
        return nodes.size();
    };
    std::vector<unsigned> indegree(nodes.size(), 0);
    for (const auto& e : edges) ++indegree[indexOf(e.to)];
    std::vector<std::size_t> order;
    std::vector<std::size_t> ready;
    for (std::size_t i = 0; i < nodes.size(); ++i) if (!indegree[i]) ready.push_back(i);
    while (!ready.empty()) {
        const auto v = ready.back(); ready.pop_back();
        order.push_back(v);
        for (const auto& e : edges) {
            if (indexOf(e.from) != v) continue;
            const auto to = indexOf(e.to);
            if (--indegree[to] == 0) ready.push_back(to);
        }
    }
    if (order.size() != nodes.size()) return out;
    out.ok = true;
    out.arrival.assign(nodes.size(), 0);
    for (const auto v : order) {
        unsigned best = 0;
        for (const auto& e : edges) if (indexOf(e.to) == v) {
            best = std::max(best, out.arrival[indexOf(e.from)]);
        }
        const auto own = (nodes[v].bypassed || nodes[v].kind == NodeClass::passthrough)
                             ? 0u : nodes[v].processingLatency;
        out.arrival[v] = best + own;
        out.maxArrival = std::max(out.maxArrival, out.arrival[v]);
    }
    for (std::size_t v = 0; v < nodes.size(); ++v) {
        unsigned best = 0;
        std::size_t inputs = 0;
        for (const auto& e : edges) if (indexOf(e.to) == v) {
            ++inputs;
            best = std::max(best, out.arrival[indexOf(e.from)]);
        }
        if (inputs < 2) continue;
        for (const auto& e : edges) if (indexOf(e.to) == v) {
            const unsigned c = best - out.arrival[indexOf(e.from)];
            if (c) out.compensations.push_back({e.from, e.to, c});
        }
    }
    std::sort(out.compensations.begin(), out.compensations.end(),
              [](const LA::Compensation& a, const LA::Compensation& b) {
                  return a.to != b.to ? a.to < b.to : a.from < b.from;
              });
    return out;
}
static void checkPlanAgainstReference(const LA::Plan& plan,
                                      const std::vector<LA::Edge>& edges,
                                      const RefPlan& ref) {
    CHECK(plan.ok() && ref.ok);
    CHECK(plan.maxArrival() == ref.maxArrival);
    const auto comps = plan.compensations();
    CHECK(comps.size() == ref.compensations.size());
    const auto common = std::min(comps.size(), ref.compensations.size());
    for (std::size_t i = 0; i < common; ++i) {
        CHECK(comps[i].from == ref.compensations[i].from);
        CHECK(comps[i].to == ref.compensations[i].to);
        CHECK(comps[i].frames == ref.compensations[i].frames);
    }
    for (const auto& e : edges) {
        unsigned expected = 0;
        for (const auto& c : ref.compensations)
            if (c.from == e.from && c.to == e.to) expected = c.frames;
        unsigned frames = std::numeric_limits<unsigned>::max();
        const auto lookup = plan.compensationFor(e.from, e.to, frames);
        CHECK(lookup == LA::Plan::Lookup::legal);
        if (lookup == LA::Plan::Lookup::legal) CHECK(frames == expected);
        CHECK(plan.hasLegalEdge(e.from, e.to));
    }
}

// Every branch must land on the same sample (deviation 0, within the <=1
// requirement) and the summed join must contain exactly one nonzero sample
// whose amplitude equals the branch count.
static void checkJoinAligned(const LA::Plan& p,
                             const std::vector<std::tuple<unsigned, unsigned, unsigned>>& branches) {
    CHECK(p.ok());
    if (branches.empty()) { CHECK(!branches.empty()); return; } // No branch: fail, no peak to index.
    std::array<float, kBuf> sum{};
    long peak = -1;
    for (const auto& b : branches) {
        auto buf = branch(p, std::get<0>(b), std::get<2>(b), std::get<1>(b));
        const long pos = firstNonzero(buf);
        CHECK(pos >= 0);
        if (pos < 0) continue; // Silent branch already counted as a failure.
        if (peak < 0) peak = pos;
        CHECK(pos >= peak - 1 && pos <= peak + 1);
        sum = addBuffers(sum, buf);
    }
    if (peak < 0) { CHECK(peak >= 0); return; } // All silent: never index sum with size_t(-1).
    CHECK(firstNonzero(sum) == peak);
    CHECK(nonzeroCount(sum) == 1);
    CHECK(std::fabs(sum[static_cast<std::size_t>(peak)] - static_cast<float>(branches.size())) < 0.01f);
}

int main() {
    // Dry vs hard-processing branch: dry is shifted by the compensation.
    {
        auto p = LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 37),
                              nd(3, NodeClass::passthrough)}, {{1, 3}, {2, 3}});
        checkJoinAligned(p, {{1, 0, 3}, {2, 37, 3}});
        CHECK(findComp(p, 1, 3) == 37 && findComp(p, 2, 3) == 0);
    }
    // Unequal multi-branch join.
    {
        auto p = LA::compute({nd(1, NodeClass::processing, 10), nd(2, NodeClass::processing, 200),
                              nd(3, NodeClass::passthrough), nd(4, NodeClass::passthrough)},
                             {{1, 4}, {2, 4}, {3, 4}});
        CHECK(p.ok()); // 200-frame delay is plan-only (beyond the 256 buffer is still in range)
        CHECK(findComp(p, 1, 4) == 190 && findComp(p, 3, 4) == 200 && findComp(p, 2, 4) == 0);
    }
    // Unequal join rendered in-buffer.
    {
        auto p = LA::compute({nd(1, NodeClass::processing, 10), nd(2, NodeClass::processing, 120),
                              nd(3, NodeClass::passthrough), nd(4, NodeClass::passthrough)},
                             {{1, 4}, {2, 4}, {3, 4}});
        checkJoinAligned(p, {{1, 10, 4}, {2, 120, 4}, {3, 0, 4}});
    }
    // Chained joins: render stage 1, then stage 2 from the aligned output
    // latency (50) against the 30-frame branch.
    {
        auto p = LA::compute({nd(1, NodeClass::processing, 50), nd(2, NodeClass::passthrough),
                              nd(3, NodeClass::passthrough), nd(4, NodeClass::processing, 30),
                              nd(5, NodeClass::passthrough)}, {{1, 3}, {2, 3}, {3, 5}, {4, 5}});
        checkJoinAligned(p, {{1, 50, 3}, {2, 0, 3}});
        CHECK(findComp(p, 4, 5) == 20 && findComp(p, 3, 5) == 0);
        checkJoinAligned(p, {{3, 50, 5}, {4, 30, 5}}); // node 3 arrival is 50
    }
    // Creative echo: no compensation; dry peak stays at 0, echo at 96.
    {
        auto p = LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::creative, 0, 96),
                              nd(3, NodeClass::passthrough)}, {{1, 3}, {2, 3}});
        CHECK(p.ok() && p.compensations().empty());
        auto dry = branch(p, 1, 3, 0);
        auto echo = renderImpulse(96); // creativeDelay only, no hard latency
        CHECK(firstNonzero(dry) == 0);
        CHECK(firstNonzero(echo) == 96);
        auto sum = addBuffers(dry, echo);
        CHECK(nonzeroCount(sum) == 2 && firstNonzero(sum) == 0);
        // Large creative delay (15120) is also plan-only and still excluded.
        auto big = LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::creative, 0, 15120),
                                nd(3, NodeClass::passthrough)}, {{1, 3}, {2, 3}});
        CHECK(big.ok() && big.compensations().empty());
    }
    // Creative node with BOTH hard processing and creative delay: hard
    // latency is aligned separately, creative tail stays at hard+creative.
    {
        auto p = LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::creative, 24, 96),
                              nd(3, NodeClass::passthrough)}, {{1, 3}, {2, 3}});
        CHECK(p.ok());
        CHECK(findComp(p, 1, 3) == 24 && findComp(p, 2, 3) == 0);
        auto dry = branch(p, 1, 3, 0);
        auto wet = renderImpulse(24 + findComp(p, 2, 3)); // hard only
        CHECK(firstNonzero(dry) == 24 && firstNonzero(wet) == 24);
        CHECK(firstNonzero(renderImpulse(24 + 96)) == 120); // creative tail preserved
    }
    // Bypassed processing contributes no hard latency.
    {
        auto p = LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 24, 0, 48000, 1, true),
                              nd(3, NodeClass::passthrough)}, {{1, 3}, {2, 3}});
        CHECK(p.ok() && p.compensations().empty());
    }
    // A valid plan preserves its validated clock identity and frame unit.
    // Other sample rates remain legal inside the pure planner; downstream
    // native adapters decide whether they can bind that clock.
    {
        auto p = LA::compute({nd(1, NodeClass::passthrough, 0, 0, 96000, 2),
                              nd(2, NodeClass::processing, 480, 0, 96000, 2),
                              nd(3, NodeClass::passthrough, 0, 0, 96000, 2)},
                             {{1, 3}, {2, 3}});
        CHECK(p.ok() && p.clock().sampleRate == 96000 && p.clock().domain == 2);
        CHECK(findComp(p, 1, 3) == 480);
        LA::Plan copy(p);
        CHECK(copy.clock().sampleRate == 96000 && copy.clock().domain == 2);
        LA::Plan moved(std::move(p));
        CHECK(moved.clock().sampleRate == 96000 && moved.clock().domain == 2);
        CHECK(p.clock().sampleRate == 0 && p.clock().domain == 0);
    }
    // Rejections (directed): clocks, unknown enum, duplicate edge, limits.
    auto expectBad = [](LA::Plan p, LA::Problem want) {
        CHECK(!p.ok() && p.problem() == want);
        CHECK(p.compensations().empty() && p.maxArrival() == 0); // no partial residue
        CHECK(p.clock().sampleRate == 0 && p.clock().domain == 0);
    };
    expectBad(LA::compute({nd(1, NodeClass::passthrough, 0, 0, 48000), nd(2, NodeClass::passthrough, 0, 0, 44100)}, {{1, 2}}), LA::Problem::clockMismatch);
    expectBad(LA::compute({nd(1, NodeClass::passthrough, 0, 0, 48000, 1), nd(2, NodeClass::passthrough, 0, 0, 48000, 2)}, {{1, 2}}), LA::Problem::clockMismatch);
    expectBad(LA::compute({nd(1, NodeClass::passthrough, 0, 0, 48000, 0)}, {}), LA::Problem::badClock);
    expectBad(LA::compute({nd(1, static_cast<NodeClass>(99))}, {}), LA::Problem::unknownNode);
    expectBad(LA::compute({nd(1, NodeClass::unknown)}, {}), LA::Problem::unknownNode);
    expectBad(LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)}, {{1, 2}, {1, 2}}), LA::Problem::duplicateEdge);
    expectBad(LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)}, {{1, 2}, {2, 1}}), LA::Problem::cycle);
    expectBad(LA::compute({nd(1, NodeClass::passthrough)}, {{1, 9}}), LA::Problem::danglingEdge);
    expectBad(LA::compute({nd(1, NodeClass::passthrough), nd(1, NodeClass::passthrough)}, {}), LA::Problem::duplicateNode);
    expectBad(LA::compute({}, {}), LA::Problem::empty);
    expectBad(LA::compute({nd(1, NodeClass::processing, 48001)}, {}), LA::Problem::invalidLatency);
    // Overflow: first node alone would set maxArrival 48000 before the reject.
    expectBad(LA::compute({nd(1, NodeClass::processing, 48000), nd(2, NodeClass::processing, 48000)}, {{1, 2}}), LA::Problem::invalidLatency);
    // Contradictory fields reject instead of silently dropping a field.
    expectBad(LA::compute({nd(1, NodeClass::processing, 10, 96)}, {}), LA::Problem::invalidLatency);
    expectBad(LA::compute({nd(1, NodeClass::passthrough, 10)}, {}), LA::Problem::invalidLatency);
    expectBad(LA::compute({nd(1, NodeClass::passthrough, 0, 96)}, {}), LA::Problem::invalidLatency);
    // Over limits: 65 nodes, then 129 edges.
    {
        std::vector<Node> many;
        for (unsigned i = 1; i <= 65; ++i) many.push_back(nd(i, NodeClass::passthrough));
        expectBad(LA::compute(many, {}), LA::Problem::tooLarge);
        std::vector<LA::Edge> edges;
        for (unsigned i = 0; i < 129; ++i) edges.push_back({1, 2});
        expectBad(LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)}, edges), LA::Problem::tooLarge);
    }
    // Full-size graph: 64 nodes and 128 edge DAG with hard processing,
    // creative-only and creative+hard nodes, bypassed contributions and
    // legal zero-compensation edges. Compare every legal edge lookup and
    // the sorted compensation list/max arrival to the simple reference.
    {
        constexpr unsigned kNodeCount = LA::maxNodes;
        constexpr unsigned kEdgeCount = LA::maxEdges;
        const auto idOf = [](unsigned i) { return 1000u + i * 7u; };
        std::vector<Node> nodes;
        nodes.reserve(kNodeCount);
        for (unsigned i = 0; i < kNodeCount; ++i) {
            Node n{};
            n.id = idOf(i);
            n.clock = LA::Clock{48000, 1};
            switch (i % 4) {
                case 0:
                    n.kind = NodeClass::passthrough;
                    break;
                case 1:
                    n.kind = NodeClass::processing;
                    n.processingLatency = 5u + (i * 11u) % 113u;
                    n.bypassed = (i % 16u == 5u);
                    break;
                case 2:
                    n.kind = NodeClass::creative;
                    n.processingLatency = 7u + (i * 17u) % 71u;
                    n.creativeDelay = 100u + (i * 29u) % 2000u;
                    n.bypassed = (i % 16u == 6u);
                    break;
                default:
                    n.kind = NodeClass::processing;
                    n.processingLatency = 3u + (i * 19u) % 131u;
                    break;
            }
            nodes.push_back(n);
        }
        std::vector<LA::Edge> edges;
        edges.reserve(kEdgeCount);
        for (unsigned i = 0; i + 1 < kNodeCount; ++i)
            edges.push_back({idOf(i), idOf(i + 1)});
        for (unsigned i = 0; i + 3 < kNodeCount; ++i)
            edges.push_back({idOf(i), idOf(i + 3)});
        for (unsigned i = 0; i < 4; ++i)
            edges.push_back({idOf(i), idOf(i + 5)});
        CHECK(nodes.size() == 64 && edges.size() == 128);

        auto plan = LA::compute(nodes, edges);
        const auto ref = referencePlan(nodes, edges);
        CHECK(plan.ok() && ref.ok);
        checkPlanAgainstReference(plan, edges, ref);

        // Every node 0..62 feeds a multi-input join (so its reference
        // arrival is checked through edge compensation), and node 63 is the
        // terminal node whose arrival is maxArrival.
        for (unsigned i = 0; i + 1 < kNodeCount; ++i) {
            bool feedsJoin = false;
            for (const auto& e : edges) if (e.from == idOf(i)) {
                unsigned incoming = 0;
                for (const auto& in : edges) if (in.to == e.to) ++incoming;
                if (incoming >= 2) feedsJoin = true;
            }
            CHECK(feedsJoin);
        }
        CHECK(ref.arrival.back() == ref.maxArrival);

        std::size_t zeroLegal = 0, nonzeroLegal = 0;
        for (const auto& e : edges) {
            unsigned frames = 0;
            const auto lookup = plan.compensationFor(e.from, e.to, frames);
            CHECK(lookup == LA::Plan::Lookup::legal);
            if (lookup == LA::Plan::Lookup::legal) {
                if (frames == 0) ++zeroLegal;
                else ++nonzeroLegal;
            }
        }
        CHECK(zeroLegal > 0 && nonzeroLegal > 0);
        unsigned unknownFrames = 999;
        CHECK(plan.compensationFor(idOf(63), idOf(0), unknownFrames) ==
              LA::Plan::Lookup::unknownEdge);
        CHECK(!plan.hasLegalEdge(idOf(63), idOf(0)));
        CHECK(plan.compensationFor(idOf(63), idOf(63), unknownFrames) ==
              LA::Plan::Lookup::unknownEdge);

        // Changing creative delay alone must not alter hard alignment.
        auto creativeNodes = nodes;
        for (auto& n : creativeNodes)
            if (n.kind == NodeClass::creative) n.creativeDelay += 1234u;
        auto creativePlan = LA::compute(creativeNodes, edges);
        CHECK(creativePlan.ok() && creativePlan.maxArrival() == plan.maxArrival());
        CHECK(creativePlan.compensations().size() == plan.compensations().size());

        // Reordered nodes/edges produce the same public plan contents.
        std::vector<Node> permNodes = nodes;
        std::reverse(permNodes.begin(), permNodes.end());
        std::vector<LA::Edge> permEdges = edges;
        std::reverse(permEdges.begin(), permEdges.end());
        std::rotate(permEdges.begin(), permEdges.begin() + 45, permEdges.end());
        auto permPlan = LA::compute(permNodes, permEdges);
        const auto permRef = referencePlan(permNodes, permEdges);
        CHECK(permPlan.ok() && permRef.ok);
        checkPlanAgainstReference(permPlan, permEdges, permRef);
        CHECK(permPlan.maxArrival() == plan.maxArrival());
        CHECK(permPlan.compensations().size() == plan.compensations().size());
        const auto baseComps = plan.compensations();
        const auto permComps = permPlan.compensations();
        const auto commonComps = std::min(baseComps.size(), permComps.size());
        for (std::size_t i = 0; i < commonComps; ++i) {
            CHECK(baseComps[i].from == permComps[i].from);
            CHECK(baseComps[i].to == permComps[i].to);
            CHECK(baseComps[i].frames == permComps[i].frames);
        }

        // Full-size rejection variants keep the first-error categories:
        // cycles, duplicate/dangling edges, limits, node/clock/latency errors.
        auto cycleEdges = edges;
        cycleEdges.back() = {idOf(63), idOf(0)};
        expectBad(LA::compute(nodes, cycleEdges), LA::Problem::cycle);
        auto dupEdges = edges;
        dupEdges.back() = edges.front();
        expectBad(LA::compute(nodes, dupEdges), LA::Problem::duplicateEdge);
        auto danglingEdges = edges;
        danglingEdges.back() = {idOf(0), 999999u};
        expectBad(LA::compute(nodes, danglingEdges), LA::Problem::danglingEdge);
        auto tooManyEdges = edges;
        tooManyEdges.push_back(edges.front());
        expectBad(LA::compute(nodes, tooManyEdges), LA::Problem::tooLarge);
        auto dupNodes = nodes;
        dupNodes.back().id = nodes.front().id;
        expectBad(LA::compute(dupNodes, edges), LA::Problem::duplicateNode);
        auto badClockNodes = nodes;
        badClockNodes.back().clock.domain = 0;
        expectBad(LA::compute(badClockNodes, edges), LA::Problem::badClock);
        auto mismatchNodes = nodes;
        mismatchNodes.back().clock.sampleRate = 44100;
        expectBad(LA::compute(mismatchNodes, edges), LA::Problem::clockMismatch);
        auto unknownNodes = nodes;
        unknownNodes.back().kind = NodeClass::unknown;
        expectBad(LA::compute(unknownNodes, edges), LA::Problem::unknownNode);
        auto contradictoryNodes = nodes;
        contradictoryNodes.back().creativeDelay = 1;
        expectBad(LA::compute(contradictoryNodes, edges), LA::Problem::invalidLatency);
        auto overflowNodes = nodes;
        overflowNodes.back().processingLatency = LA::maxProcessingLatency;
        expectBad(LA::compute(overflowNodes, edges), LA::Problem::invalidLatency);
    }
    // First-error priority across node and edge validation stages.
    {
        expectBad(LA::compute({nd(1, NodeClass::unknown), nd(2, NodeClass::passthrough)},
                             {{1, 9}}), LA::Problem::unknownNode);
        expectBad(LA::compute({nd(1, NodeClass::passthrough, 0, 0, 48000),
                              nd(2, NodeClass::passthrough, 0, 0, 44100)},
                             {{1, 2}, {1, 2}}), LA::Problem::clockMismatch);
        expectBad(LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)},
                             {{1, 2}, {1, 2}, {1, 9}}), LA::Problem::duplicateEdge);
        expectBad(LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)},
                             {{1, 9}, {1, 2}, {1, 2}}), LA::Problem::danglingEdge);
        expectBad(LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)},
                             {{1, 2}, {1, 2}, {2, 1}}), LA::Problem::duplicateEdge);
    }
    // Holder: a failed update keeps the previous valid plan untouched.
    {
        LA::Holder h;
        CHECK(h.update({nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 12), nd(3, NodeClass::passthrough)}, {{1, 3}, {2, 3}}));
        CHECK(h.current() != nullptr && findComp(*h.current(), 1, 3) == 12);
        CHECK(!h.update({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)}, {{1, 2}, {2, 1}}));
        CHECK(h.current() != nullptr && findComp(*h.current(), 1, 3) == 12 && h.current()->compensations().size() == 1);
    }
    // Plan moves leave the source fail-closed while copies remain complete
    // legal snapshots; the moved-to destination keeps the original contents.
    {
        static_assert(std::is_copy_constructible_v<LA::Plan>);
        static_assert(std::is_copy_assignable_v<LA::Plan>);
        static_assert(std::is_nothrow_move_constructible_v<LA::Plan>);
        static_assert(std::is_nothrow_move_assignable_v<LA::Plan>);
        const auto join = [](unsigned delay) {
            return LA::compute({nd(1, NodeClass::passthrough),
                                nd(2, NodeClass::processing, delay),
                                nd(3, NodeClass::passthrough)},
                               {{1, 3}, {2, 3}});
        };
        auto source = join(12);
        CHECK(source.ok() && source.maxArrival() == 12);
        const LA::Plan snapshot(source);
        CHECK(snapshot.ok() && snapshot.maxArrival() == 12 &&
              snapshot.hasLegalEdge(1, 3) && snapshot.hasLegalEdge(2, 3) &&
              findComp(snapshot, 1, 3) == 12);

        LA::Plan moved(std::move(source));
        CHECK(!source.ok() && source.problem() == LA::Problem::empty);
        CHECK(source.compensations().empty() && source.maxArrival() == 0);
        CHECK(!source.hasLegalEdge(1, 3));
        unsigned sourceFrames = 7;
        CHECK(source.compensationFor(1, 3, sourceFrames) ==
              LA::Plan::Lookup::invalidPlan);
        CHECK(sourceFrames == 7);
        CHECK(moved.ok() && moved.maxArrival() == 12 &&
              findComp(moved, 1, 3) == 12 && moved.hasLegalEdge(2, 3));
        CHECK(snapshot.ok() && findComp(snapshot, 1, 3) == 12 &&
              snapshot.maxArrival() == 12);

        LA::Plan copied = join(5);
        CHECK(copied.ok());
        copied = snapshot; // Copy assignment keeps a separate legal snapshot.
        CHECK(copied.ok() && findComp(copied, 1, 3) == 12 &&
              copied.hasLegalEdge(2, 3));

        auto moveTarget = join(3);
        auto moveSource = join(27);
        moveTarget = std::move(moveSource);
        CHECK(moveTarget.ok() && moveTarget.maxArrival() == 27 &&
              findComp(moveTarget, 1, 3) == 27 &&
              moveTarget.hasLegalEdge(2, 3));
        CHECK(!moveSource.ok() && moveSource.problem() == LA::Problem::empty);
        CHECK(moveSource.compensations().empty() &&
              moveSource.maxArrival() == 0 &&
              !moveSource.hasLegalEdge(1, 3));
        // A moved-from rejected plan still fails closed.
        auto rejected = LA::compute({}, {});
        auto rejectedMoved(std::move(rejected));
        CHECK(!rejected.ok() && !rejectedMoved.ok() &&
              rejectedMoved.problem() == LA::Problem::empty);
    }
    if (failures) { std::cerr << failures << " check(s) failed\n"; return 1; }
    std::cout << "latency_alignment_tests: ok\n";
    return 0;
}
