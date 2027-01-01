// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic, device-free checks for fw::LatencyAlignment.
// Real bounded float buffers: an impulse is shifted sample-by-sample and
// branch buffers are accumulated at the join. CHECK (not assert) so the
// tests still run and fail under -DNDEBUG / Release.
#include "audio/latency_alignment.hpp"
#include <array>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <tuple>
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
    // Rejections (directed): clocks, unknown enum, duplicate edge, limits.
    auto expectBad = [](LA::Plan p, LA::Problem want) {
        CHECK(!p.ok() && p.problem() == want);
        CHECK(p.compensations().empty() && p.maxArrival() == 0); // no partial residue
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
    // Holder: a failed update keeps the previous valid plan untouched.
    {
        LA::Holder h;
        CHECK(h.update({nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 12), nd(3, NodeClass::passthrough)}, {{1, 3}, {2, 3}}));
        CHECK(h.current() != nullptr && findComp(*h.current(), 1, 3) == 12);
        CHECK(!h.update({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)}, {{1, 2}, {2, 1}}));
        CHECK(h.current() != nullptr && findComp(*h.current(), 1, 3) == 12 && h.current()->compensations().size() == 1);
    }
    if (failures) { std::cerr << failures << " check(s) failed\n"; return 1; }
    std::cout << "latency_alignment_tests: ok\n";
    return 0;
}
