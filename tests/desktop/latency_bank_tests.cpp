// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic, device-free checks for fw::LatencyCompensatorBank.
// Real Frame samples; CHECK (not assert) so tests run under -DNDEBUG.
#include "audio/latency_bank.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>
#if defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
#endif
#if defined(__GNUC__) && !defined(__clang__)
// GCC 16 flags our test-wide malloc-backed operator new/delete pair when
// inlined into library vectors even though both sides are replaced together.
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

using namespace fw;
using LA = LatencyAlignment;
using Node = LA::Node;
using NodeClass = LA::NodeClass;

static bool g_forbidAlloc = false;
static bool g_failAlloc = false;
static int g_forbiddenAllocations = 0;
void* operator new(std::size_t bytes) {
    if (g_forbidAlloc) ++g_forbiddenAllocations;
    if (g_failAlloc) throw std::bad_alloc{};
    void* p = std::malloc(bytes == 0 ? 1 : bytes);
    if (!p) throw std::bad_alloc{};
    return p;
}
struct ScopedAllocFailure {
    ScopedAllocFailure() noexcept { g_failAlloc = true; }
    ~ScopedAllocFailure() { g_failAlloc = false; }
    ScopedAllocFailure(const ScopedAllocFailure&) = delete;
    ScopedAllocFailure& operator=(const ScopedAllocFailure&) = delete;
};
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }

static_assert(!std::is_copy_constructible_v<LatencyCompensatorBank>,
              "bank cannot be copied");
static_assert(!std::is_copy_assignable_v<LatencyCompensatorBank>,
              "bank cannot be copy-assigned");
static_assert(!std::is_move_constructible_v<LatencyCompensatorBank>,
              "bank cannot be moved");
static_assert(!std::is_move_assignable_v<LatencyCompensatorBank>,
              "bank cannot be move-assigned");
// Cross-platform byte bounds: one stereo frame is two 4-byte floats and the
// fixed ring/metadata constants keep their exact relationship.
static_assert(sizeof(Frame) == 2 * sizeof(float) && sizeof(float) == 4);
static_assert(LatencyCompensator::subChannels == 2);
static_assert(LatencyCompensator::ringCapacity == 48001);
static_assert(LatencyCompensator::storageBytes == 384008);
static_assert(LatencyCompensatorBank::steadyBudgetBytes == 4u * 1024u * 1024u);
static_assert(LatencyCompensatorBank::maxNonZeroEdges == 10);
static_assert(LatencyCompensatorBank::maxTotalBytes ==
              LatencyCompensatorBank::steadyBudgetBytes);
static_assert(LatencyCompensatorBank::metadataBudgetBytes >=
              2 * LatencyCompensatorBank::maxNonZeroEdges *
                  sizeof(LatencyCompensator));
static_assert(LatencyCompensatorBank::maxPeakBytes ==
              2 * LatencyCompensatorBank::steadyBudgetBytes +
                  LatencyCompensatorBank::metadataBudgetBytes);
static_assert(LatencyCompensatorBank::metadataBudgetBytes <
              std::numeric_limits<std::size_t>::max() / 4);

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
    CHECK(b.process(b.currentTicket(), from, to, in, out));
    return out;
}

int main() {
    // Unprepared bank publishes nothing.
    {
        LatencyCompensatorBank b;
        std::vector<Frame> out(4, Frame{9.0f, 9.0f});
        CHECK(!b.process(b.currentTicket(), 1, 3, impulseBlock(4, 0), out));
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
        CHECK(!b.process(b.currentTicket(), 1, 9, impulseBlock(4, 0), out));
        CHECK(out[0].l == 9.0f && out[3].r == 9.0f);
        CHECK(!b.process(b.currentTicket(), 1, 3, impulseBlock(8, 0), out));
        CHECK(out[0].l == 9.0f && out[3].r == 9.0f);
        // Partial overlap rejected; in-place is safe.
        std::vector<Frame> shared(16, Frame{9.0f, 9.0f});
        shared[0] = Frame{1.0f, 0.0f};
        CHECK(!b.process(b.currentTicket(), 1, 3, std::span<const Frame>(shared.data(), 8),
                              std::span<Frame>(shared.data() + 4, 8)));
        CHECK(shared[4].l == 9.0f);
        std::vector<Frame> inplace = impulseBlock(64, 0);
        CHECK(b.process(b.currentTicket(), 1, 3, std::span<const Frame>(inplace.data(), inplace.size()),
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
        const auto ticket = b.currentTicket();
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(20, 0))) == -1);
        auto bad = LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)},
                               {{1, 2}, {2, 1}});
        CHECK(!b.prepare(bad));
        CHECK(b.currentTicket() == ticket);
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(50, 999))) == 17); // History survived.
        CHECK(b.prepare(fanPlan(1, 10))); // Same edges, new delay.
        CHECK(b.generation() == 2);
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(64, 0))) == 10); // Not stale 17.
    }
    // A moved-from Plan is rejected by prepare() and preserves the bank's
    // prior plan, ticket, generation and pending history; the move
    // destination stays a complete legal plan and installs normally.
    {
        LatencyCompensatorBank b;
        CHECK(b.prepare(fanPlan(1, 37))); // join 3, edge 1->3 delay 37.
        const auto ticket = b.currentTicket();
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(20, 0))) == -1);
        auto source = fanPlan(1, 10); // Legal replacement, same edge delay 10.
        CHECK(source.ok());
        LA::Plan destination(std::move(source));
        CHECK(!source.ok() && source.problem() == LA::Problem::empty);
        CHECK(source.compensations().empty() && source.maxArrival() == 0 &&
              !source.hasLegalEdge(1, 3));
        CHECK(!b.prepare(source));
        CHECK(b.generation() == 1 && b.nonZeroEdgeCount() == 1);
        CHECK(b.currentTicket() == ticket);
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(50, 999))) == 17);
        CHECK(destination.ok() && destination.hasLegalEdge(1, 3));
        CHECK(b.prepare(destination));
        CHECK(b.generation() == 2);
        const auto fresh = b.currentTicket();
        CHECK(fresh != ticket && fresh.owner == ticket.owner);
        std::vector<Frame> stale(8, Frame{9.0f, 9.0f});
        CHECK(!b.process(ticket, 1, 3, impulseBlock(8, 0), stale));
        CHECK(stale[0].l == 9.0f && stale[7].r == 9.0f);
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(64, 0))) == 10);
    }
    // reset() clears history but keeps the configuration, generation and
    // current owner-bound ticket.
    {
        LatencyCompensatorBank b;
        CHECK(b.prepare(fanPlan(1, 37)));
        const auto ticket = b.currentTicket();
        CHECK(ticket.valid());
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(20, 0))) == -1);
        b.reset();
        CHECK(b.generation() == 1);
        CHECK(b.currentTicket() == ticket);
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(64, 0))) == 37);
        std::vector<Frame> out(64);
        CHECK(b.process(ticket, 1, 3, impulseBlock(64, 0), out));
        CHECK(firstNonzeroL(out) == 37);
    }
    // Legal zero-compensation edge: in-place and empty spans return without
    // copying, writing or allocating; distinct spans still copy. Wrong
    // ticket, unknown edge, size mismatch and partial overlap publish nothing.
    {
        LatencyCompensatorBank b;
        CHECK(b.prepare(fanPlan(1, 37))); // 1->3 delay 37, 2->3 legal zero.
        const auto ticket = b.currentTicket();

        std::vector<Frame> inplace = impulseBlock(32, 7);
        const auto snapshot = inplace;
        std::vector<Frame> copyIn = impulseBlock(24, 5);
        std::vector<Frame> copyOut(copyIn.size(), Frame{9.0f, 9.0f});
        g_forbiddenAllocations = 0;
        g_forbidAlloc = true;
        const bool inPlaceOk = b.process(
            ticket, 2, 3, std::span<const Frame>(inplace.data(), inplace.size()),
            std::span<Frame>(inplace.data(), inplace.size()));
        const bool emptyOk =
            b.process(ticket, 2, 3, std::span<const Frame>{}, std::span<Frame>{});
        const bool copyOk = b.process(ticket, 2, 3, copyIn, copyOut);
        g_forbidAlloc = false;
        CHECK(inPlaceOk && emptyOk && copyOk);
        CHECK(g_forbiddenAllocations == 0);
        CHECK(framesEqual(inplace, snapshot));
        CHECK(framesEqual(copyOut, copyIn));

        std::vector<Frame> refused = snapshot;
        const auto inSpan = std::span<const Frame>(refused.data(), refused.size());
        const auto outSpan = std::span<Frame>(refused.data(), refused.size());
        CHECK(!b.process(LatencyCompensatorBank::Ticket{ticket.owner, ticket.generation + 1},
                         2, 3, inSpan, outSpan));
        CHECK(!b.process(LatencyCompensatorBank::Ticket{ticket.owner + 1, ticket.generation},
                         2, 3, inSpan, outSpan));
        CHECK(!b.process(ticket, 2, 9, inSpan, outSpan));
        CHECK(framesEqual(refused, snapshot));

        std::vector<Frame> shared(16, Frame{9.0f, 9.0f});
        shared[0] = Frame{1.0f, 0.0f};
        CHECK(!b.process(ticket, 2, 3, std::span<const Frame>(shared.data(), 8),
                         std::span<Frame>(shared.data() + 4, 8)));
        CHECK(shared[0].l == 1.0f && shared[4].l == 9.0f && shared[11].r == 9.0f);

        auto smallInput = impulseBlock(8, 0);
        std::vector<Frame> wrongOut(4, Frame{9.0f, 9.0f});
        CHECK(!b.process(ticket, 2, 3, smallInput, wrongOut));
        CHECK(wrongOut[0].l == 9.0f && wrongOut[3].r == 9.0f);

#if defined(__linux__)
        // A read-only page accepted as both spans proves no store occurs.
        const long pageSize = sysconf(_SC_PAGESIZE);
        CHECK(pageSize > 0);
        if (pageSize > 0) {
            void* page = mmap(nullptr, static_cast<std::size_t>(pageSize),
                              PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            CHECK(page != MAP_FAILED);
            if (page != MAP_FAILED) {
                auto* frames = static_cast<Frame*>(page);
                frames[0] = Frame{0.25f, -0.5f};
                frames[1] = Frame{-0.0f, 1.25f};
                CHECK(mprotect(page, static_cast<std::size_t>(pageSize), PROT_READ) == 0);
                CHECK(b.process(ticket, 2, 3, std::span<const Frame>(frames, 2),
                                std::span<Frame>(const_cast<Frame*>(frames), 2)));
                CHECK(mprotect(page, static_cast<std::size_t>(pageSize),
                               PROT_READ | PROT_WRITE) == 0);
                CHECK(frames[0].l == 0.25f && frames[0].r == -0.5f);
                CHECK(frames[1].l == 0.0f && frames[1].r == 1.25f);
                CHECK(munmap(page, static_cast<std::size_t>(pageSize)) == 0);
            }
        }
#endif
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
    // Read-only PlanFit estimate reports validity, committed/new ring bytes,
    // metadata-inclusive peak and structured failures without allocating or
    // touching the current plan or ticket.
    {
        LatencyCompensatorBank b;
        const auto one = fanPlan(1, 37);
        const auto fitOne = b.estimatePlan(one);
        CHECK(fitOne.ok() && fitOne.currentSteadyBytes == 0 &&
              fitOne.nextNonZeroEdges == 1 &&
              fitOne.nextSteadyBytes == LatencyCompensator::storageBytes &&
              fitOne.peakBytes == LatencyCompensator::storageBytes +
                                       LatencyCompensatorBank::metadataBudgetBytes);
        CHECK(b.prepare(one));
        const auto fitSame = b.estimatePlan(one);
        CHECK(fitSame.ok() &&
              fitSame.currentSteadyBytes == LatencyCompensator::storageBytes &&
              fitSame.peakBytes == 2 * LatencyCompensator::storageBytes +
                                       LatencyCompensatorBank::metadataBudgetBytes);
        const auto ten = fanPlan(10, 10);
        g_forbiddenAllocations = 0;
        g_forbidAlloc = true;
        const auto fitTen = b.estimatePlan(ten);
        g_forbidAlloc = false;
        CHECK(fitTen.ok() && fitTen.nextNonZeroEdges == 10 &&
              g_forbiddenAllocations == 0);
        const auto tooMany = b.estimatePlan(fanPlan(11, 10));
        CHECK(tooMany.problem ==
              LatencyCompensatorBank::FitProblem::nonzeroEdgesExceeded);
        auto movedSource = fanPlan(1, 10);
        LA::Plan movedDestination(std::move(movedSource));
        CHECK(b.estimatePlan(movedSource).problem ==
              LatencyCompensatorBank::FitProblem::invalidPlan);
        CHECK(b.estimatePlan(movedDestination).ok());
    }
    // Allocation failure after the first new entry is allocated:
    // prepare() returns false, no exception escapes, and the previous
    // generation, edge count, history and resources are all intact.
    {
        LatencyCompensatorBank b;
        CHECK(b.prepare(fanPlan(1, 37))); // join 3, one non-zero edge
        const auto ticket = b.currentTicket();
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(20, 0))) == -1);
        const auto bytesBefore = b.allocatedBytes();
        b.armAllocationFailureAfterEntriesForTests(1);
        CHECK(!b.prepare(fanPlan(2, 10))); // Fails after 1 of 2 entries.
        CHECK(b.generation() == 1 && b.nonZeroEdgeCount() == 1);
        CHECK(b.currentTicket() == ticket);
        CHECK(b.allocatedBytes() == bytesBefore);
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(50, 999))) == 17); // History intact.
        CHECK(b.prepare(fanPlan(2, 10))); // Fault was single-shot; recovery works.
        CHECK(b.generation() == 2 && b.nonZeroEdgeCount() == 2);
    }
    // Compound replacement transaction: a valid old plan with two delayed
    // edges and pending history survives invalid, over-budget and
    // allocation-failed replacements (same old plan edges, owner ticket,
    // generation, resource count and history); a second independent bank
    // stays untouched, and a later valid replacement retires the old
    // ticket/history and exposes only the new topology.
    {
        LatencyCompensatorBank b;
        CHECK(b.prepare(fanPlan(2, 37))); // joins 4/5, edges 1->4 and 1->5 delay 37.
        const auto ticket = b.currentTicket();
        const auto bytesBefore = b.allocatedBytes();
        CHECK(firstNonzeroL(run(b, 1, 4, impulseBlock(20, 0))) == -1);

        LatencyCompensatorBank other;
        CHECK(other.prepare(fanPlan(1, 11)));
        const auto otherTicket = other.currentTicket();
        CHECK(firstNonzeroL(run(other, 1, 3, impulseBlock(4, 0))) == -1);

        const auto invalid = LA::compute(
            {nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)},
            {{1, 2}, {2, 1}});
        CHECK(!b.prepare(invalid));

        const auto overBudget = fanPlan(11, 10); // 11 non-zero edges > budget.
        CHECK(overBudget.ok());
        CHECK(!b.prepare(overBudget));

        const auto replacement = fanPlan(3, 10); // Different edges: 1->5, 1->6, 1->7.
        CHECK(replacement.ok());
        b.armAllocationFailureAfterEntriesForTests(2); // Fault after 2 of 3 entries.
        CHECK(!b.prepare(replacement));

        CHECK(b.generation() == 1 && b.nonZeroEdgeCount() == 2);
        CHECK(b.currentTicket() == ticket && b.allocatedBytes() == bytesBefore);
        // Old plan topology is intact: old edge delays, old zero edge legal,
        // replacement-only edge unknown, pending old history still emerges.
        CHECK(firstNonzeroL(run(b, 1, 4, impulseBlock(50, 999))) == 17);
        auto zeroIn = impulseBlock(8, 3);
        CHECK(framesEqual(run(b, 2, 4, zeroIn), zeroIn)); // old legal zero edge.
        std::vector<Frame> refused(8, Frame{9.0f, 9.0f});
        CHECK(!b.process(ticket, 1, 6, impulseBlock(8, 0), refused));
        CHECK(refused[0].l == 9.0f && refused[7].r == 9.0f);
        // Independent bank and its own pending history are untouched.
        CHECK(other.generation() == 1 && other.currentTicket() == otherTicket);
        CHECK(firstNonzeroL(run(other, 1, 3, impulseBlock(64, 999))) == 7);

        CHECK(b.prepare(replacement)); // Fault was single-shot; recovery works.
        CHECK(b.generation() == 2 && b.nonZeroEdgeCount() == 3);
        const auto fresh = b.currentTicket();
        CHECK(fresh.valid() && fresh != ticket && fresh.owner == ticket.owner);
        std::vector<Frame> stale(8, Frame{9.0f, 9.0f});
        CHECK(!b.process(ticket, 1, 4, impulseBlock(8, 0), stale));
        CHECK(stale[0].l == 9.0f && stale[7].r == 9.0f);
        CHECK(!b.process(fresh, 1, 4, impulseBlock(8, 0), stale)); // Old edge gone.
        CHECK(firstNonzeroL(run(b, 1, 6, impulseBlock(64, 0))) == 10); // New edge, fresh history.
    }
    // Holder replacement transaction: invalid, allocation-failed and valid
    // updates either keep the exact previous snapshot or replace it whole.
    {
        LA::Holder h;
        CHECK(h.update({nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 12),
                        nd(3, NodeClass::passthrough)}, {{1, 3}, {2, 3}}));
        const LA::Plan* before = h.current();
        CHECK(before != nullptr && before->maxArrival() == 12);
        CHECK(!h.update({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)},
                        {{1, 2}, {2, 1}}));
        CHECK(h.current() == before && h.current()->maxArrival() == 12);

        std::vector<Node> nextNodes{nd(1, NodeClass::passthrough),
                                    nd(2, NodeClass::processing, 5),
                                    nd(3, NodeClass::passthrough)};
        std::vector<LA::Edge> nextEdges{{1, 3}, {2, 3}};
        {
            ScopedAllocFailure fail;
            CHECK(!h.update(nextNodes, nextEdges));
        }
        CHECK(h.current() == before && h.current()->maxArrival() == 12);
        unsigned frames = 0;
        CHECK(h.current()->compensationFor(1, 3, frames) == LA::Plan::Lookup::legal &&
              frames == 12);

        CHECK(h.update(nextNodes, nextEdges));
        CHECK(h.current() != nullptr && h.current()->maxArrival() == 5);
        frames = 0;
        CHECK(h.current()->compensationFor(1, 3, frames) == LA::Plan::Lookup::legal &&
              frames == 5);
    }
    // Owner-bound ticket-checked process: invalid, stale or future tickets
    // are rejected for the same edge; reset() keeps generation and ticket.
    {
        LatencyCompensatorBank b;
        CHECK(!b.currentTicket().valid());
        std::vector<Frame> cold(4, Frame{9.0f, 9.0f});
        CHECK(!b.process(LatencyCompensatorBank::Ticket{1, 1}, 1, 3,
                         impulseBlock(4, 0), cold));
        CHECK(cold[0].l == 9.0f && cold[3].r == 9.0f);
        CHECK(b.prepare(fanPlan(1, 37)));
        const auto gen = b.generation();
        const auto ticket = b.currentTicket();
        CHECK(gen == 1 && ticket.valid() && ticket.generation == 1 && ticket.owner != 0);
        using Ticket = LatencyCompensatorBank::Ticket;
        std::vector<Frame> out(4, Frame{9.0f, 9.0f});
        CHECK(!b.process(Ticket{0, 0}, 1, 3, impulseBlock(4, 0), out));
        CHECK(!b.process(Ticket{0, 1}, 1, 3, impulseBlock(4, 0), out));
        CHECK(!b.process(Ticket{ticket.owner, 0}, 1, 3, impulseBlock(4, 0), out));
        CHECK(!b.process(Ticket{ticket.owner, gen - 1}, 1, 3, impulseBlock(4, 0), out));
        CHECK(out[0].l == 9.0f && out[3].r == 9.0f); // Not published.
        CHECK(!b.process(Ticket{ticket.owner, gen + 1}, 1, 3, impulseBlock(4, 0), out));
        CHECK(b.process(ticket, 1, 3, impulseBlock(64, 0), out) == false); // Size mismatch, still false.
        auto in64 = impulseBlock(64, 0);
        std::vector<Frame> out64(64);
        CHECK(b.process(ticket, 1, 3, in64, out64));
        CHECK(b.prepare(fanPlan(1, 10)));
        const auto fresh = b.currentTicket();
        CHECK(fresh.valid() && fresh != ticket && fresh.owner == ticket.owner &&
              fresh.generation == 2);
        CHECK(!b.process(ticket, 1, 3, in64, out64)); // Stale ticket.
        CHECK(b.process(fresh, 1, 3, in64, out64));
        b.reset();
        CHECK(b.generation() == 2 && b.currentTicket() == fresh);
    }
    // Independent banks both prepare at generation 1 but have distinct
    // owners: foreign tickets are refused without consuming history, while
    // each owner's ticket runs its own distinct delay and pulse normally.
    {
        LatencyCompensatorBank a, b;
        CHECK(a.prepare(fanPlan(1, 37)));
        CHECK(b.prepare(fanPlan(1, 11)));
        const auto ticketA = a.currentTicket();
        const auto ticketB = b.currentTicket();
        CHECK(ticketA.valid() && ticketB.valid());
        CHECK(a.generation() == 1 && b.generation() == 1);
        CHECK(ticketA.generation == 1 && ticketB.generation == 1);
        CHECK(ticketA.owner != 0 && ticketB.owner != 0 &&
              ticketA.owner != ticketB.owner);
        CHECK(ticketA != ticketB);

        std::vector<Frame> untouched(8, Frame{9.0f, 9.0f});
        CHECK(!a.process(ticketB, 1, 3, impulseBlock(8, 0), untouched));
        CHECK(untouched[0].l == 9.0f && untouched[7].r == 9.0f);
        CHECK(!b.process(ticketA, 1, 3, impulseBlock(8, 0), untouched));
        CHECK(untouched[0].l == 9.0f && untouched[7].r == 9.0f);

        const auto outA = run(a, 1, 3, impulseBlock(64, 0));
        CHECK(firstNonzeroL(outA) == 37);
        std::vector<Frame> pulseB(64, Frame{0.0f, 0.0f});
        pulseB[0] = Frame{-0.75f, 0.25f};
        std::vector<Frame> rawB(64);
        CHECK(b.process(ticketB, 1, 3, pulseB, rawB));
        CHECK(firstNonzeroL(rawB) == 11);
        CHECK(rawB[11].l == -0.75f && rawB[11].r == 0.25f);

        // Same bank: new prepare retires the old ticket; the other bank's
        // ticket and pending history stay valid and untouched.
        CHECK(a.prepare(fanPlan(1, 10)));
        const auto freshA = a.currentTicket();
        CHECK(freshA.valid() && freshA != ticketA &&
              freshA.owner == ticketA.owner);
        std::vector<Frame> stale(8, Frame{9.0f, 9.0f});
        CHECK(!a.process(ticketA, 1, 3, impulseBlock(8, 0), stale));
        CHECK(stale[0].l == 9.0f && stale[7].r == 9.0f);
        const auto freshOutA = run(a, 1, 3, impulseBlock(64, 0));
        CHECK(firstNonzeroL(freshOutA) == 10);
        const auto outBAgain = run(b, 1, 3, impulseBlock(64, 0));
        CHECK(firstNonzeroL(outBAgain) == 11);
    }
    // Estimate/prepare consistency across 0/1/10/11 non-zero edges,
    // moved-from/invalid plans and injected allocation failure. The
    // estimate stays read-only and allocation-free, and ok() never implies
    // that a later allocation-failed prepare() must succeed.
    {
        LatencyCompensatorBank b;
        const auto zero = fanPlan(0, 10);
        CHECK(zero.ok());
        const auto fitZero = b.estimatePlan(zero);
        CHECK(fitZero.ok() && fitZero.nextNonZeroEdges == 0 &&
              fitZero.nextSteadyBytes == 0 &&
              fitZero.peakBytes == LatencyCompensatorBank::metadataBudgetBytes);
        CHECK(b.prepare(zero));
        CHECK(b.generation() == 1 && b.nonZeroEdgeCount() == 0 &&
              b.allocatedBytes() == 0 && b.currentTicket().valid());

        const auto one = fanPlan(1, 37);
        const auto fitOne = b.estimatePlan(one);
        CHECK(fitOne.ok() && fitOne.currentSteadyBytes == 0 &&
              fitOne.nextNonZeroEdges == 1 &&
              fitOne.nextSteadyBytes == LatencyCompensator::storageBytes &&
              fitOne.peakBytes == LatencyCompensator::storageBytes +
                                   LatencyCompensatorBank::metadataBudgetBytes);
        CHECK(b.prepare(one));
        CHECK(b.generation() == 2 && b.nonZeroEdgeCount() == 1);

        const auto ten = fanPlan(10, 10);
        const auto fitTen = b.estimatePlan(ten);
        CHECK(fitTen.ok() &&
              fitTen.currentSteadyBytes == LatencyCompensator::storageBytes &&
              fitTen.nextNonZeroEdges == 10 &&
              fitTen.nextSteadyBytes == 10 * LatencyCompensator::storageBytes &&
              fitTen.peakBytes == 11 * LatencyCompensator::storageBytes +
                                   LatencyCompensatorBank::metadataBudgetBytes);
        CHECK(b.prepare(ten));
        const auto ticketTen = b.currentTicket();
        CHECK(b.generation() == 3 && b.nonZeroEdgeCount() == 10);
        // Pending history on edge 1->12 (delay 10): 5 frames have not emerged.
        CHECK(firstNonzeroL(run(b, 1, 12, impulseBlock(5, 0))) == -1);

        const auto eleven = fanPlan(11, 10);
        const auto fitEleven = b.estimatePlan(eleven);
        CHECK(fitEleven.problem ==
                  LatencyCompensatorBank::FitProblem::nonzeroEdgesExceeded &&
              fitEleven.currentSteadyBytes ==
                  10 * LatencyCompensator::storageBytes &&
              fitEleven.nextNonZeroEdges == 11 &&
              fitEleven.nextSteadyBytes == 11 * LatencyCompensator::storageBytes &&
              fitEleven.peakBytes == 21 * LatencyCompensator::storageBytes +
                                      LatencyCompensatorBank::metadataBudgetBytes);
        CHECK(!fitEleven.ok() && !b.prepare(eleven));
        CHECK(b.generation() == 3 && b.nonZeroEdgeCount() == 10 &&
              b.currentTicket() == ticketTen &&
              b.allocatedBytes() == 10 * LatencyCompensator::storageBytes);
        // Neither the estimate nor the failed prepare touched history: the
        // stored 5-sample impulse emerges 5 frames into the next block.
        CHECK(firstNonzeroL(run(b, 1, 12, impulseBlock(16, 999))) == 5);

        auto movedSource = fanPlan(1, 10);
        LA::Plan movedDestination(std::move(movedSource));
        const auto fitMoved = b.estimatePlan(movedSource);
        CHECK(fitMoved.problem == LatencyCompensatorBank::FitProblem::invalidPlan &&
              !fitMoved.ok() && !b.prepare(movedSource));
        CHECK(b.generation() == 3 && b.nonZeroEdgeCount() == 10 &&
              b.currentTicket() == ticketTen);
        const auto fitDestination = b.estimatePlan(movedDestination);
        CHECK(fitDestination.ok() &&
              fitDestination.currentSteadyBytes ==
                  10 * LatencyCompensator::storageBytes);
        CHECK(b.prepare(movedDestination));
        CHECK(b.generation() == 4 && b.nonZeroEdgeCount() == 1);
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(64, 0))) == 10);
    }
    {
        LatencyCompensatorBank b;
        CHECK(b.prepare(fanPlan(1, 37)));
        const auto ticket = b.currentTicket();
        const auto bytesBefore = b.allocatedBytes();
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(20, 0))) == -1);
        const auto candidate = fanPlan(2, 10);
        b.armAllocationFailureAfterEntriesForTests(1);
        const auto fit = b.estimatePlan(candidate);
        CHECK(fit.ok() &&
              fit.currentSteadyBytes == LatencyCompensator::storageBytes &&
              fit.nextNonZeroEdges == 2);
        CHECK(!b.prepare(candidate));
        CHECK(b.generation() == 1 && b.nonZeroEdgeCount() == 1 &&
              b.currentTicket() == ticket && b.allocatedBytes() == bytesBefore);
        CHECK(firstNonzeroL(run(b, 1, 3, impulseBlock(50, 999))) == 17);
        CHECK(b.estimatePlan(candidate).ok());
        CHECK(b.prepare(candidate));
        CHECK(b.generation() == 2 && b.nonZeroEdgeCount() == 2 &&
              b.currentTicket() != ticket);
    }

    // Finite extreme and subnormal input survives all maximum-count delayed
    // edges unchanged at the bounded 10-edge steady budget; static byte
    // assertions above pin the cross-platform ring/metadata accounting.
    {
        LatencyCompensatorBank b;
        CHECK(b.prepare(fanPlan(10, 10)));
        CHECK(b.nonZeroEdgeCount() == 10);
        const auto ticket = b.currentTicket();
        std::vector<Frame> input(128, Frame{});
        input[0] = Frame{std::numeric_limits<float>::max() / 4.0f,
                         -std::numeric_limits<float>::max() / 4.0f};
        input[1] = Frame{std::numeric_limits<float>::denorm_min(),
                         -std::numeric_limits<float>::denorm_min()};
        input[2] = Frame{-0.0f, 0.0f};
        for (std::size_t i = 3; i < input.size(); ++i)
            input[i] = Frame{static_cast<float>(i) / 64.0f,
                             -static_cast<float>(i) / 128.0f};
        for (unsigned j = 0; j < 10; ++j) {
            std::vector<Frame> output(input.size(), Frame{9.0f, 9.0f});
            CHECK(b.process(ticket, 1, 12 + j, input, output));
            for (std::size_t i = 0; i < output.size(); ++i) {
                CHECK(std::isfinite(output[i].l) && std::isfinite(output[i].r));
                const Frame want = i < 10 ? Frame{} : input[i - 10];
                CHECK(output[i].l == want.l && output[i].r == want.r);
            }
        }
        CHECK(b.generation() == 1 && b.nonZeroEdgeCount() == 10);
    }
    if (failures) { std::cerr << failures << " check(s) failed\n"; return 1; }
    std::cout << "latency_bank_tests: ok\n";
    return 0;
}
