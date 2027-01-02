// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic, device-free execution checks for fw::LatencyCompensator.
// Real Frame samples through bounded blocks; CHECK (not assert) so the
// tests still run and fail under -DNDEBUG / Release.
#include "audio/latency_compensator.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iostream>
#include <limits>
#include <memory>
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
// Plan: dry node 1 vs hard-processing node 2 (proc frames), join at 3.
static LA::Plan joinPlan(unsigned proc) {
    return LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, proc),
                        nd(3, NodeClass::passthrough)}, {{1, 3}, {2, 3}});
}
static std::vector<Frame> impulseBlock(std::size_t n, std::size_t at, float l = 1.0f, float r = 0.0f) {
    std::vector<Frame> v(n);
    if (at < n) v[at] = Frame{l, r};
    return v;
}
static long firstNonzero(const std::vector<Frame>& v) {
    for (std::size_t i = 0; i < v.size(); ++i)
        if (std::fabs(v[i].l) > 0.5f || std::fabs(v[i].r) > 0.5f) return static_cast<long>(i);
    return -1;
}
static long firstNonzeroL(const std::vector<Frame>& v) {
    for (std::size_t i = 0; i < v.size(); ++i) if (std::fabs(v[i].l) > 0.5f) return static_cast<long>(i);
    return -1;
}
static long firstNonzeroR(const std::vector<Frame>& v) {
    for (std::size_t i = 0; i < v.size(); ++i) if (std::fabs(v[i].r) > 0.5f) return static_cast<long>(i);
    return -1;
}
static bool framesEqual(const std::vector<Frame>& a, const std::vector<Frame>& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(),
                      [](Frame x, Frame y) { return x.l == y.l && x.r == y.r; });
}
// LatencyCompensator owns a 384,008-byte ring, so allocate it on the
// heap: several stack instances in main() exceeded MSVC's default
// 1 MiB stack reserve under Release optimisation (Windows-only
// segfault). The production header is unchanged; process() stays
// no-allocation.
static std::unique_ptr<LatencyCompensator> makeCompensator() {
    return std::make_unique<LatencyCompensator>();
}
static std::vector<Frame> run(LatencyCompensator& c, const std::vector<Frame>& in) {
    std::vector<Frame> out(in.size());
    CHECK(c.process(in, out));
    return out;
}
static bool framesBitEqual(const std::vector<Frame>& a, const std::vector<Frame>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::bit_cast<std::uint32_t>(a[i].l) != std::bit_cast<std::uint32_t>(b[i].l) ||
            std::bit_cast<std::uint32_t>(a[i].r) != std::bit_cast<std::uint32_t>(b[i].r))
            return false;
    return true;
}
static bool allZeroFrames(const std::vector<Frame>& v) {
    return std::all_of(v.begin(), v.end(),
                       [](Frame f) { return f.l == 0.0f && f.r == 0.0f; });
}
static float syntheticSample(std::uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return static_cast<float>(state >> 8) * (1.0f / 16777216.0f) - 0.5f;
}
static std::vector<Frame> syntheticBlock(std::size_t n, std::uint32_t seed) {
    std::vector<Frame> v(n);
    for (auto& f : v) f = Frame{syntheticSample(seed), syntheticSample(seed)};
    return v;
}
// Independent per-frame reference: an explicit deque of pending samples,
// cleared directly on reset. Chunk boundaries must not affect its output.
class ReferenceDelay {
public:
    explicit ReferenceDelay(unsigned delay) : delay_(delay) {}
    void reset() { history_.clear(); }
    std::vector<Frame> process(const std::vector<Frame>& input) {
        std::vector<Frame> out(input.size());
        for (std::size_t i = 0; i < input.size(); ++i) {
            if (delay_ == 0) {
                out[i] = input[i];
                continue;
            }
            if (history_.size() < delay_) out[i] = Frame{0.0f, 0.0f};
            else {
                out[i] = history_.front();
                history_.pop_front();
            }
            history_.push_back(input[i]);
        }
        return out;
    }
private:
    unsigned delay_;
    std::deque<Frame> history_;
};
static std::vector<Frame> runChunked(LatencyCompensator& c, const std::vector<Frame>& input,
                                     const std::vector<std::size_t>& chunks) {
    std::vector<Frame> out;
    out.reserve(input.size());
    std::size_t at = 0, index = 0;
    while (at < input.size()) {
        const std::size_t size = std::min(chunks[index++ % chunks.size()], input.size() - at);
        const std::vector<Frame> block(input.begin() + at, input.begin() + at + size);
        const auto produced = run(c, block);
        out.insert(out.end(), produced.begin(), produced.end());
        at += size;
    }
    return out;
}
static std::vector<Frame> runChunked(ReferenceDelay& r, const std::vector<Frame>& input,
                                     const std::vector<std::size_t>& chunks) {
    std::vector<Frame> out;
    out.reserve(input.size());
    std::size_t at = 0, index = 0;
    while (at < input.size()) {
        const std::size_t size = std::min(chunks[index++ % chunks.size()], input.size() - at);
        const std::vector<Frame> block(input.begin() + at, input.begin() + at + size);
        const auto produced = r.process(block);
        out.insert(out.end(), produced.begin(), produced.end());
        at += size;
    }
    return out;
}
static std::vector<Frame> runChunkedInPlace(LatencyCompensator& c,
                                            const std::vector<Frame>& input,
                                            const std::vector<std::size_t>& chunks) {
    std::vector<Frame> data = input;
    std::size_t at = 0, index = 0;
    while (at < data.size()) {
        const std::size_t size = std::min(chunks[index++ % chunks.size()], data.size() - at);
        const std::span<const Frame> in(data.data() + at, size);
        const std::span<Frame> out(data.data() + at, size);
        CHECK(c.process(in, out));
        at += size;
    }
    return data;
}

int main() {
    // Zero compensation is transparent, sample for sample, across blocks.
    {
        auto c = makeCompensator();
        CHECK(c->configure(joinPlan(37), 2, 3)); // Latest branch: no entry.
        CHECK(c->delayFrames() == 0 && c->configured());
        auto in = impulseBlock(128, 5, 0.75f, -0.5f);
        auto out = run(*c, in);
        CHECK(framesEqual(out, in));
        CHECK(framesEqual(run(*c, impulseBlock(64, 0, 1.0f, 1.0f)), impulseBlock(64, 0, 1.0f, 1.0f)));
    }
    // Zero compensation preserves every bit exactly, including signed zero,
    // subnormal and non-finite synthetic patterns.
    {
        auto c = makeCompensator();
        CHECK(c->configure(joinPlan(37), 2, 3));
        CHECK(c->delayFrames() == 0 && c->configured());
        const std::vector<Frame> in = {
            Frame{-0.0f, 0.0f},
            Frame{std::numeric_limits<float>::denorm_min(),
                  -std::numeric_limits<float>::denorm_min()},
            Frame{std::numeric_limits<float>::infinity(),
                  -std::numeric_limits<float>::infinity()},
            Frame{std::numeric_limits<float>::quiet_NaN(), -1.5f},
            Frame{0.75f, -0.5f}};
        const auto out = run(*c, in);
        CHECK(framesBitEqual(out, in));
    }
    // Delay 37 from the plan, impulse at 0 -> peak at 37; second block
    // keeps continuity (impulse at 128 -> peak at 165).
    {
        auto c = makeCompensator();
        CHECK(c->configure(joinPlan(37), 1, 3));
        CHECK(c->delayFrames() == 37);
        auto out1 = run(*c, impulseBlock(128, 0));
        CHECK(firstNonzeroL(out1) == 37 && std::fabs(out1[37].l - 1.0f) < 1e-6f);
        auto out2 = run(*c, impulseBlock(128, 0));
        CHECK(firstNonzeroL(out2) == 37); // Global peak 165, block-local 37.
    }
    // Cross-block straddle: impulse in a 20-frame block, delay 37 lands
    // at index 17 of the next block; nothing leaks early.
    {
        auto c = makeCompensator();
        CHECK(c->configure(joinPlan(37), 1, 3));
        auto out1 = run(*c, impulseBlock(20, 0));
        CHECK(firstNonzero(out1) == -1);
        auto out2 = run(*c, impulseBlock(50, 999));
        CHECK(firstNonzeroL(out2) == 17);
    }
    // Delay 1 (minimum legal non-zero).
    {
        auto c = makeCompensator();
        CHECK(c->configure(joinPlan(1), 1, 3));
        CHECK(firstNonzeroL(run(*c, impulseBlock(16, 0))) == 1);
    }
    // Stereo isolation: L impulse at 0, R impulse at 2, delay 3.
    {
        auto c = makeCompensator();
        CHECK(c->configure(joinPlan(3), 1, 3));
        auto in = impulseBlock(32, 0, 1.0f, 0.0f);
        in[2].r = 0.8f;
        auto out = run(*c, in);
        CHECK(firstNonzeroL(out) == 3 && firstNonzeroR(out) == 5);
        CHECK(std::fabs(out[3].r) < 1e-6f && std::fabs(out[5].l) < 1e-6f);
    }
    // Maximum legal delay 48000, fed in 480-frame blocks.
    {
        auto c = makeCompensator();
        CHECK(c->configure(joinPlan(48000), 1, 3));
        CHECK(c->delayFrames() == 48000);
        long peak = -1;
        for (unsigned block = 0; block < 101 && peak < 0; ++block) {
            auto out = run(*c, impulseBlock(480, block == 0 ? 0 : 999));
            const long local = firstNonzeroL(out);
            if (local >= 0) peak = static_cast<long>(block * 480) + local;
            else CHECK(std::all_of(out.begin(), out.end(), [](Frame f) { return f.l == 0.0f && f.r == 0.0f; }));
        }
        CHECK(peak == 48000);
    }
    // Reset clears history but keeps the delay.
    {
        auto c = makeCompensator();
        CHECK(c->configure(joinPlan(37), 1, 3));
        CHECK(firstNonzeroL(run(*c, impulseBlock(64, 0))) == 37);
        c->reset();
        CHECK(c->delayFrames() == 37);
        auto out = run(*c, impulseBlock(64, 0));
        CHECK(firstNonzeroL(out) == 37); // Not 37+64 from stale history.
    }
    // Repeated reset with old non-zero history at different ring positions:
    // the next block must read zero during warm-up, then a fresh pulse
    // appears at exactly the configured delay.
    {
        const unsigned delay = 37;
        auto c = makeCompensator();
        CHECK(c->configure(joinPlan(delay), 1, 3));
        const std::array<std::size_t, 6> oldPositions = {
            0, 1, delay - 1, 480, LatencyCompensator::ringCapacity - delay,
            LatencyCompensator::ringCapacity - 1};
        for (const auto oldPos : oldPositions) {
            std::vector<Frame> old(oldPos + 1, Frame{0.0f, 0.0f});
            old[oldPos] = Frame{0.875f, -0.625f};
            (void)run(*c, old); // Populate old history in a distinct slot.
            c->reset();
            c->reset(); // Repeated reset stays empty.
            CHECK(c->delayFrames() == delay);
            const auto quiet = run(*c, std::vector<Frame>(2 * delay + 16, Frame{0.0f, 0.0f}));
            CHECK(allZeroFrames(quiet));
            auto fresh = run(*c, impulseBlock(delay + 16, 0, 0.75f, -0.25f));
            CHECK(framesEqual(fresh, impulseBlock(delay + 16, delay, 0.75f, -0.25f)));
        }
    }
    // Reference equivalence over different delays, block splits, full ring
    // wraps and a mid-stream reset. Real Frame samples are compared exactly.
    {
        const std::array<unsigned, 5> delays = {1, 3, 37, 480, 48000};
        const std::vector<std::size_t> chunks = {1, 7, 64, 129, 480, 1009};
        for (const unsigned delay : delays) {
            auto c = makeCompensator();
            CHECK(c->configure(joinPlan(delay), 1, 3));
            ReferenceDelay reference(delay);
            const std::size_t frames =
                std::max<std::size_t>(2 * LatencyCompensator::ringCapacity, 2 * delay + 97);
            const auto input = syntheticBlock(frames, 0x13579bdfu + delay);
            const auto got = runChunked(*c, input, chunks);
            const auto expected = runChunked(reference, input, chunks);
            CHECK(framesEqual(got, expected));
            c->reset();
            reference.reset();
            const auto tail = syntheticBlock(frames / 2 + 31, 0x2468ace0u + delay);
            const auto gotTail = runChunked(*c, tail, chunks);
            const auto expectedTail = runChunked(reference, tail, chunks);
            CHECK(framesEqual(gotTail, expectedTail));
        }
    }
    // Fully in-place blocks are bit-exact against the independent reference
    // across zero/max delays, warm-up, ring wraps, varied chunk sizes and a
    // reset in the middle of the stream (empty spans are a safe no-op).
    {
        const std::array<unsigned, 4> delays = {0, 1, 37, 48000};
        const std::vector<std::size_t> chunks = {1, 7, 64, 129, 480, 1009};
        for (const unsigned delay : delays) {
            auto c = makeCompensator();
            CHECK(c->configure(joinPlan(delay), 1, 3));
            CHECK(c->delayFrames() == delay);
            ReferenceDelay reference(delay);
            const std::size_t frames =
                std::max<std::size_t>(2 * LatencyCompensator::ringCapacity, 2 * delay + 97);
            auto input = syntheticBlock(frames, 0x31415926u + delay);
            input[0] = Frame{-0.0f, std::numeric_limits<float>::denorm_min()};
            input[frames / 2] = Frame{std::numeric_limits<float>::denorm_min(), -0.0f};
            const auto got = runChunkedInPlace(*c, input, chunks);
            const auto expected = runChunked(reference, input, chunks);
            CHECK(framesBitEqual(got, expected));
            c->reset();
            reference.reset();
            CHECK(c->process(std::span<const Frame>{}, std::span<Frame>{}));
            auto tail = syntheticBlock(frames / 2 + 31, 0x27182818u + delay);
            tail[0] = Frame{0.0f, -0.0f};
            tail[tail.size() / 2] =
                Frame{-std::numeric_limits<float>::denorm_min(), std::numeric_limits<float>::denorm_min()};
            const auto gotTail = runChunkedInPlace(*c, tail, chunks);
            const auto expectedTail = runChunked(reference, tail, chunks);
            CHECK(framesBitEqual(gotTail, expectedTail));
        }
    }
    // Rejections preserve the previous configuration and history.
    {
        auto c = makeCompensator();
        CHECK(c->configure(joinPlan(37), 1, 3));
        CHECK(firstNonzeroL(run(*c, impulseBlock(20, 0))) == -1); // Warming up.
        auto bad = LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)}, {{1, 2}, {2, 1}});
        CHECK(!c->configure(bad, 1, 3));
        CHECK(c->delayFrames() == 37);
        auto out = run(*c, impulseBlock(50, 999));
        CHECK(firstNonzeroL(out) == 17); // History survived the failed configure.
        auto empty = LA::compute({}, {});
        CHECK(!c->configure(empty, 1, 3));
        CHECK(c->delayFrames() == 37);
    }
    // Size mismatch leaves output untouched and reports failure.
    {
        auto c = makeCompensator();
        CHECK(c->configure(joinPlan(37), 1, 3));
        std::vector<Frame> out(4, Frame{9.0f, 9.0f});
        CHECK(!c->process(impulseBlock(8, 0), out));
        CHECK(out.size() == 4 && out[0].l == 9.0f && out[3].r == 9.0f);
    }
    // Unconfigured: process reports failure and publishes nothing.
    {
        auto c = makeCompensator();
        CHECK(!c->configured());
        std::vector<Frame> out(4, Frame{9.0f, 9.0f});
        CHECK(!c->process(impulseBlock(4, 0), out));
        CHECK(out[0].l == 9.0f && out[3].r == 9.0f);
    }
    // Partially overlapping spans are rejected without touching output;
    // a fully in-place span is safe and delays correctly.
    {
        auto c = makeCompensator();
        CHECK(c->configure(joinPlan(3), 1, 3));
        std::vector<Frame> shared(16, Frame{9.0f, 9.0f});
        shared[0] = Frame{1.0f, 0.0f};
        CHECK(!c->process(std::span<const Frame>(shared.data(), 8),
                         std::span<Frame>(shared.data() + 4, 8))); // Offset overlap.
        CHECK(shared[4].l == 9.0f && shared[11].r == 9.0f); // Untouched.
        std::vector<Frame> inplace = impulseBlock(16, 0);
        CHECK(c->process(std::span<const Frame>(inplace.data(), inplace.size()),
                        std::span<Frame>(inplace.data(), inplace.size())));
        CHECK(firstNonzeroL(inplace) == 3);
    }
    // A rejected partial overlap does not advance history or warm-up.
    {
        auto c = makeCompensator();
        CHECK(c->configure(joinPlan(37), 1, 3));
        auto warm = run(*c, impulseBlock(20, 0)); // Impulse at global frame 0.
        CHECK(firstNonzeroL(warm) == -1);
        std::vector<Frame> shared(16, Frame{9.0f, 9.0f});
        shared[0] = Frame{1.0f, 0.0f};
        CHECK(!c->process(std::span<const Frame>(shared.data(), 8),
                          std::span<Frame>(shared.data() + 4, 8)));
        CHECK(shared[4].l == 9.0f && shared[11].r == 9.0f);
        auto tail = run(*c, impulseBlock(50, 999));
        CHECK(firstNonzeroL(tail) == 17); // Global 37, not skipped by rejected call.
    }
    // Plan identity: a failed compute() result is not valid, non-existent
    // edges are rejected, legal zero-compensation edges pass. Hand-built
    // or edited plans are impossible: Plan state is private and only
    // compute() constructs it.
    {
        auto c = makeCompensator();
        auto failed = LA::compute({}, {});
        CHECK(!failed.ok());
        CHECK(!c->configure(failed, 1, 3));
        auto good = joinPlan(37);
        CHECK(!c->configure(good, 1, 9)); // No such edge in the graph.
        CHECK(!c->configure(good, 2, 1)); // Reversed edge is not legal.
        CHECK(c->configure(good, 2, 3));  // Legal edge, zero compensation.
        CHECK(c->delayFrames() == 0);
    }
    // compensationFor distinguishes invalid plans, unknown edges and
    // legal zero-compensation edges (no tampering path exists).
    {
        auto good = joinPlan(37);
        unsigned frames = 999;
        CHECK(good.compensationFor(1, 3, frames) == LA::Plan::Lookup::legal && frames == 37);
        CHECK(good.compensationFor(2, 3, frames) == LA::Plan::Lookup::legal && frames == 0);
        CHECK(good.compensationFor(1, 9, frames) == LA::Plan::Lookup::unknownEdge);
        auto failed = LA::compute({}, {});
        CHECK(failed.compensationFor(1, 3, frames) == LA::Plan::Lookup::invalidPlan);
    }
    if (failures) { std::cerr << failures << " check(s) failed\n"; return 1; }
    std::cout << "latency_compensator_tests: ok\n";
    return 0;
}
