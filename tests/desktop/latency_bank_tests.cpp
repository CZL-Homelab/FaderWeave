// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic, device-free checks for fw::LatencyCompensatorBank.
// Real Frame samples; CHECK (not assert) so tests run under -DNDEBUG.
#include "audio/latency_bank.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <vector>

using namespace fw;
using LA = LatencyAlignment;
using Node = LA::Node;
using NodeClass = LA::NodeClass;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { ++failures; \
    std::cerr << __FILE__ << ':' << __LINE__ << ": CHECK failed: " #cond "\n"; } } while (0)

static Node nd(unsigned id, NodeClass k, unsigned proc = 0) {
    return Node{id, k, LA::Clock{48000, 1}, proc, 0, false};
}
// Dry node 1 fans out to N joins; join j gets a processing branch of
// proc frames, so each dry edge needs proc frames of compensation.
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
static std::vector<Frame> impulseBlock(std::size_t n, std::size_t at) {
    std::vector<Frame> v(n);
    if (at < n) v[at] = Frame{1.0f, 0.0f};
    return v;
}
static bool framesEqual(const std::vector<Frame>& a, const std::vector<Frame>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
        [](Frame x, Frame y) { return x.l == y.l && x.r == y.r; });
}
static long firstNonzeroL(const std::vector<Frame>& v) {
    for (std::size_t i = 0; i < v.size(); ++i) if (std::fabs(v[i].l) > 0.5f) return static_cast<long>(i);
    return -1;
}
static std::vector<Frame> run(LatencyCompensatorBank& b, unsigned from, unsigned to,
                              const std::vector<Frame>& in) {
    std::vector<Frame> out(in.size());
    CHECK(b.process(from, to, in, out));
    return out;
}

int main() {
    // Unprepared bank publishes nothing.
    {
        LatencyCompensatorBank b;
        std::vector<Frame> out(4, Frame{9.0f, 9.0f});
        CHECK(!b.process(1, 3, impulseBlock(4, 0), out));
        CHECK(out[0].l == 9.0f && out[3].r == 9.0f);
        CHECK(b.generation() == 0 && b.nonZeroEdgeCount() == 0);
    }
    // Multi-join plan: two non-zero edges, one zero edge, cross-block.
    {
        LatencyCompensatorBank b;
        CHECK(b.prepare(fanPlan(2, 37))); // joins 4 (src 2) and 5 (src 3), both proc 37
        // Use distinct delays via a hand-built two-join plan instead.
        LA::Plan two = LA::compute(
            {nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 37),
             nd(3, NodeClass::passthrough), nd(4, NodeClass::processing, 120),
             nd(5, NodeClass::passthrough)},
            {{1, 3}, {2, 3}, {1, 5}, {4, 5}});
        CHECK(b.prepare(two));
        CHECK(b.generation() == 2);
        CHECK(b.nonZeroEdgeCount() == 2);
        CHECK(b.allocatedBytes() == 2 * LatencyCompensator::storageBytes);
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(128, 0))) == 37);
        // Edge 1->5: 120 frames over two 64-frame blocks, peak at 56 in block 2.
        CHECK(firstNonzeroL(run(b, 1, 5, impulseBlock(64, 0))) == -1);
        CHECK(firstNonzeroL(run(b, 1, 5, impulseBlock(64, 999))) == 56);
        // Legal zero-compensation edge (latest branch) is transparent.
        auto in = impulseBlock(32, 7);
        CHECK(framesEqual(run(b, 2, 3, in), in));
        // Unknown edge / size mismatch: false, output untouched.
        std::vector<Frame> out(4, Frame{9.0f, 9.0f});
        CHECK(!b.process(1, 9, impulseBlock(4, 0), out));
        CHECK(out[0].l == 9.0f && out[3].r == 9.0f);
        CHECK(!b.process(1, 3, impulseBlock(8, 0), out));
        CHECK(out[0].l == 9.0f && out[3].r == 9.0f);
        // Partial overlap rejected; in-place is safe.
        std::vector<Frame> shared(16, Frame{9.0f, 9.0f});
        shared[0] = Frame{1.0f, 0.0f};
        CHECK(!b.process(1, 3, std::span<const Frame>(shared.data(), 8),
                              std::span<Frame>(shared.data() + 4, 8)));
        CHECK(shared[4].l == 9.0f);
        std::vector<Frame> inplace = impulseBlock(64, 0);
        CHECK(b.process(1, 3, std::span<const Frame>(inplace.data(), inplace.size()),
                             std::span<Frame>(inplace.data(), inplace.size())));
        CHECK(firstNonzeroL(inplace) == 37);
    }
    // Budget boundary: 10 non-zero edges fit (3,840,080 <= 4 MiB),
    // 11 exceed and preserve the previous configuration and history.
    {
        LatencyCompensatorBank b;
        CHECK(b.prepare(fanPlan(10, 10)));
        CHECK(b.generation() == 1 && b.nonZeroEdgeCount() == 10);
        CHECK(b.allocatedBytes() == 10 * LatencyCompensator::storageBytes);
        CHECK(b.allocatedBytes() <= LatencyCompensatorBank::maxTotalBytes);
        CHECK(firstNonzeroL(run(b, 1, 12, impulseBlock(32, 0))) == 10); // join 12
        CHECK(!b.prepare(fanPlan(11, 10)));
        CHECK(b.generation() == 1 && b.nonZeroEdgeCount() == 10);
        // History intact: impulse already fed, next block still delayed.
        CHECK(firstNonzeroL(run(b, 1, 12, impulseBlock(32, 999))) == -1);
        auto failed = LA::compute({}, {});
        CHECK(!b.prepare(failed));
        CHECK(b.generation() == 1);
    }
    // Failed prepare preserves history; successful re-prepare clears it.
    {
        LatencyCompensatorBank b;
        CHECK(b.prepare(fanPlan(1, 37))); // join 3
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(20, 0))) == -1);
        auto bad = LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)},
                               {{1, 2}, {2, 1}});
        CHECK(!b.prepare(bad));
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(50, 999))) == 17); // History survived.
        CHECK(b.prepare(fanPlan(1, 10))); // Same edges, new delay.
        CHECK(b.generation() == 2);
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(64, 0))) == 10); // Not stale 17.
    }
    // reset() clears history but keeps the configuration.
    {
        LatencyCompensatorBank b;
        CHECK(b.prepare(fanPlan(1, 37)));
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(20, 0))) == -1);
        b.reset();
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(64, 0))) == 37);
        CHECK(b.generation() == 1);
    }
    // Peak budget: steady ring budget plus a full replacement staging
    // build; this is a ring+metadata budget, not RSS.
    {
        CHECK(LatencyCompensatorBank::steadyBudgetBytes == 4u * 1024u * 1024u);
        CHECK(LatencyCompensatorBank::metadataBudgetBytes > 0);
        CHECK(LatencyCompensatorBank::maxPeakBytes ==
              2 * LatencyCompensatorBank::steadyBudgetBytes +
              LatencyCompensatorBank::metadataBudgetBytes);
        CHECK(LatencyCompensatorBank::maxPeakBytes >=
              2 * 10 * LatencyCompensator::storageBytes);
    }
    // Allocation failure during prepare() returns false (no exception
    // escapes) and preserves the previous configuration and history.
    {
        LatencyCompensatorBank b;
        CHECK(b.prepare(fanPlan(1, 37))); // join 3
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(20, 0))) == -1);
        LatencyCompensatorBank::armAllocationFailureForTests();
        CHECK(!b.prepare(fanPlan(1, 10)));
        CHECK(b.generation() == 1);
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(50, 999))) == 17); // History intact.
        CHECK(b.prepare(fanPlan(1, 10))); // Fault was single-shot.
        CHECK(b.generation() == 2);
        // Fault also fires before any compensator is built (zero edges).
        LatencyCompensatorBank c;
        LatencyCompensatorBank::armAllocationFailureForTests();
        CHECK(!c.prepare(LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)},
                                     {{1, 2}})));
        CHECK(c.generation() == 0 && !c.prepare(LA::compute({}, {})));
    }
    // Generation-checked process: stale or future generations are
    // rejected for the same edge; reset() keeps generation and plan.
    {
        LatencyCompensatorBank b;
        CHECK(b.prepare(fanPlan(1, 37)));
        const auto gen = b.generation();
        CHECK(gen == 1);
        std::vector<Frame> out(4, Frame{9.0f, 9.0f});
        CHECK(!b.process(gen - 1, 1, 3, impulseBlock(4, 0), out));
        CHECK(out[0].l == 9.0f && out[3].r == 9.0f); // Not published.
        CHECK(!b.process(gen + 1, 1, 3, impulseBlock(4, 0), out));
        CHECK(b.process(gen, 1, 3, impulseBlock(64, 0), out) == false); // Size mismatch, still false.
        auto in64 = impulseBlock(64, 0);
        std::vector<Frame> out64(64);
        CHECK(b.process(gen, 1, 3, in64, out64));
        CHECK(b.prepare(fanPlan(1, 10)));
        CHECK(!b.process(gen, 1, 3, in64, out64)); // Stale generation.
        CHECK(b.process(2, 1, 3, in64, out64));
        b.reset();
        CHECK(b.generation() == 2);
    }
    if (failures) { std::cerr << failures << " check(s) failed\n"; return 1; }
    std::cout << "latency_bank_tests: ok\n";
    return 0;
}
