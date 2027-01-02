// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <algorithm>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace fw {

// Bounded, device-independent latency alignment for parallel branches
// meeting at a join (sound-and-routing §四). Pure computation only: no
// device, clock source, allocation policy or DSP state lives here. A
// compile happens on a control thread; the audio path applies the plan.
//
// Only *hard processing latency* is aligned. Creative delay (echo spacing,
// reverb pre-delay, chorus/flanger wander) is intentionally excluded from
// every arrival computation, so a dry branch is never delayed to chase an
// echo. Compensation is always added to the earlier branch at the join;
// the later branch keeps zero extra delay.
//
// Any invalid input (unknown node class, mixed clocks, cycle, dangling or
// duplicate edge, out-of-range or overflowing latency) rejects the whole
// plan. Callers keep their previous valid plan (see LatencyPlanHolder).
class LatencyAlignment {
public:
    static constexpr std::size_t maxNodes = 64;   // Matches workflow rackPlan.
    static constexpr std::size_t maxEdges = 128;
    static constexpr unsigned maxProcessingLatency = 48000; // 1 s at 48 kHz; audition cap.
    static constexpr unsigned maxCreativeDelay = 192000;    // 4 s at 48 kHz.
    static constexpr unsigned minSampleRate = 8000;
    static constexpr unsigned maxSampleRate = 192000;

    enum class NodeClass : std::uint8_t { passthrough, processing, creative, unknown };
    enum class Problem : std::uint8_t { none, empty, tooLarge, duplicateNode, unknownNode,
                                        badClock, clockMismatch, danglingEdge, duplicateEdge,
                                        invalidLatency, cycle };

    struct Clock {
        unsigned sampleRate = 0;
        unsigned domain = 0; // Opaque clock-domain identity; all nodes must agree.
    };
    struct Node {
        unsigned id = 0;
        NodeClass kind = NodeClass::unknown;
        Clock clock{};
        // Hard delay introduced by this node only, in frames. Ignored when
        // bypassed. Creative delay is never added to arrival latency.
        unsigned processingLatency = 0;
        unsigned creativeDelay = 0;
        bool bypassed = false;
    };
    struct Edge { unsigned from = 0, to = 0; };
    struct Compensation { unsigned from = 0, to = 0, frames = 0; };

    // A Plan is only meaningful as produced by compute(). All state is
    // private; only compute() (via friendship) can construct one, so a
    // result cannot be hand-built, deleted, or edited after the fact.
    // Callers read it through the getters below and compensationFor().
    struct Plan {
        enum class Lookup { legal, unknownEdge, invalidPlan };
        // Copying keeps an immutable snapshot of a legal plan. Moving
        // transfers that snapshot and explicitly leaves the source
        // fail-closed (empty, invalidPlan) so a moved-from plan can never
        // pass ok() and clear a bank's previous configuration.
        Plan(const Plan&) = default;
        Plan& operator=(const Plan&) = default;
        Plan(Plan&& other) noexcept
            : problem_(other.problem_),
              compensations_(std::move(other.compensations_)),
              maxArrival_(other.maxArrival_),
              fromCompute_(other.fromCompute_),
              legalEdges_(std::move(other.legalEdges_)),
              clock_(other.clock_) {
            other.failClosedAfterMove();
        }
        Plan& operator=(Plan&& other) noexcept {
            if (this != &other) {
                problem_ = other.problem_;
                compensations_ = std::move(other.compensations_);
                maxArrival_ = other.maxArrival_;
                fromCompute_ = other.fromCompute_;
                legalEdges_ = std::move(other.legalEdges_);
                clock_ = other.clock_;
                other.failClosedAfterMove();
            }
            return *this;
        }
        bool ok() const noexcept { return problem_ == Problem::none && fromCompute_; }
        Problem problem() const noexcept { return problem_; }
        std::span<const Compensation> compensations() const noexcept { return compensations_; }
        unsigned maxArrival() const noexcept { return maxArrival_; }
        // The validated clock shared by every node of a computed plan. A
        // rejected or moved-from plan reports the zero clock. Downstream
        // control owners bind this rate/domain instead of assuming all
        // frame counts belong to the native 48 kHz mixer clock.
        const Clock& clock() const noexcept { return clock_; }
        // Legal edges of the validated graph, including zero-compensation
        // edges. A legal edge with no entry has compensation 0. Both private
        // edge sets are sorted by compute() for bounded binary lookup; the
        // public compensations() order remains (to, from).
        bool hasLegalEdge(unsigned from, unsigned to) const noexcept {
            const auto it = std::lower_bound(
                legalEdges_.begin(), legalEdges_.end(), Edge{from, to},
                [](const Edge& a, const Edge& b) {
                    return a.from != b.from ? a.from < b.from : a.to < b.to;
                });
            return it != legalEdges_.end() && it->from == from && it->to == to;
        }
        Lookup compensationFor(unsigned from, unsigned to, unsigned& frames) const noexcept {
            if (!ok()) return Lookup::invalidPlan;
            if (!hasLegalEdge(from, to)) return Lookup::unknownEdge;
            frames = 0;
            const auto it = std::lower_bound(
                compensations_.begin(), compensations_.end(), Compensation{from, to, 0},
                [](const Compensation& a, const Compensation& b) {
                    return a.to != b.to ? a.to < b.to : a.from < b.from;
                });
            if (it != compensations_.end() && it->to == to && it->from == from)
                frames = it->frames;
            return Lookup::legal;
        }
    private:
        friend class LatencyAlignment;
        Plan() = default;
        void failClosedAfterMove() noexcept {
            problem_ = Problem::empty;
            compensations_.clear();
            maxArrival_ = 0;
            fromCompute_ = false;
            legalEdges_.clear();
            clock_ = {};
        }
        Problem problem_ = Problem::none;
        std::vector<Compensation> compensations_;
        unsigned maxArrival_ = 0;
        bool fromCompute_ = false;
        std::vector<Edge> legalEdges_;
        Clock clock_{};
    };

    // Compute a plan, or a rejected Plan carrying the first Problem found.
    // Never returns a partial plan.
    static Plan compute(const std::vector<Node>& nodes, const std::vector<Edge>& edges) {
        Plan plan;
        const auto reject = [&](Problem p) { plan.compensations_.clear(); plan.maxArrival_ = 0; plan.problem_ = p; return plan; };
        if (nodes.empty()) return reject(Problem::empty);
        if (nodes.size() > maxNodes || edges.size() > maxEdges) return reject(Problem::tooLarge);

        Clock clock{};
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const auto& n = nodes[i];
            // Reject unknown enum values cast into the field, not just the
            // explicit unknown enumerator.
            if (static_cast<std::uint8_t>(n.kind) > static_cast<std::uint8_t>(NodeClass::unknown))
                return reject(Problem::unknownNode);
            if (n.kind == NodeClass::unknown) return reject(Problem::unknownNode);
            if (i && std::any_of(nodes.begin(), nodes.begin() + static_cast<std::ptrdiff_t>(i),
                                 [&](const Node& o) { return o.id == n.id; }))
                return reject(Problem::duplicateNode);
            if (n.clock.sampleRate < minSampleRate || n.clock.sampleRate > maxSampleRate || n.clock.domain == 0)
                return reject(Problem::badClock); // No contract makes domain 0 a valid clock identity.
            if (i == 0) clock = n.clock;
            else if (n.clock.sampleRate != clock.sampleRate || n.clock.domain != clock.domain)
                return reject(Problem::clockMismatch);
            if (n.processingLatency > maxProcessingLatency || n.creativeDelay > maxCreativeDelay)
                return reject(Problem::invalidLatency);
            // Field separation: a creative node may carry both a hard
            // processing latency (aligned) and a creative delay (excluded).
            // Passthrough declares neither; a hard-processing node declares
            // no creative delay. Contradictory fields reject, never silently drop.
            if ((n.kind == NodeClass::passthrough && (n.processingLatency || n.creativeDelay)) ||
                (n.kind == NodeClass::processing && n.creativeDelay))
                return reject(Problem::invalidLatency);
        }
        // Resolve node ids and edge endpoints once on the control thread.
        // Later Kahn/arrival/compensation passes walk bounded adjacency
        // lists instead of rescanning all edges and linearly searching nodes.
        std::vector<std::pair<unsigned, std::size_t>> nodeIndex;
        nodeIndex.reserve(nodes.size());
        for (std::size_t i = 0; i < nodes.size(); ++i) nodeIndex.emplace_back(nodes[i].id, i);
        std::sort(nodeIndex.begin(), nodeIndex.end());
        const auto resolveNode = [&](unsigned id, std::size_t& index) -> bool {
            const auto it = std::lower_bound(
                nodeIndex.begin(), nodeIndex.end(), id,
                [](const std::pair<unsigned, std::size_t>& entry, unsigned value) {
                    return entry.first < value;
                });
            if (it == nodeIndex.end() || it->first != id) return false;
            index = it->second;
            return true;
        };
        struct ResolvedEdge {
            unsigned from = 0, to = 0;
            std::size_t fromIndex = 0, toIndex = 0;
        };
        std::vector<ResolvedEdge> resolved;
        resolved.reserve(edges.size());
        std::bitset<maxNodes * maxNodes> seenEdges;
        for (const auto& edge : edges) {
            ResolvedEdge re{edge.from, edge.to, 0, 0};
            if (!resolveNode(edge.from, re.fromIndex) || !resolveNode(edge.to, re.toIndex))
                return reject(Problem::danglingEdge);
            const std::size_t key = re.fromIndex * maxNodes + re.toIndex;
            if (seenEdges.test(key)) return reject(Problem::duplicateEdge);
            seenEdges.set(key);
            resolved.push_back(re);
        }

        const std::size_t n = nodes.size();
        std::vector<std::size_t> inCount(n, 0), outCount(n, 0);
        for (const auto& e : resolved) {
            ++outCount[e.fromIndex];
            ++inCount[e.toIndex];
        }
        std::vector<std::size_t> inBegin(n + 1, 0), outBegin(n + 1, 0);
        for (std::size_t i = 0; i < n; ++i) {
            inBegin[i + 1] = inBegin[i] + inCount[i];
            outBegin[i + 1] = outBegin[i] + outCount[i];
        }
        std::vector<std::size_t> inEdges(resolved.size()), outEdges(resolved.size());
        std::vector<std::size_t> inCursor(inBegin.begin(), inBegin.end());
        std::vector<std::size_t> outCursor(outBegin.begin(), outBegin.end());
        for (std::size_t i = 0; i < resolved.size(); ++i) {
            const auto& e = resolved[i];
            outEdges[outCursor[e.fromIndex]++] = i;
            inEdges[inCursor[e.toIndex]++] = i;
        }

        // Kahn topological order; a short order means a cycle (incl. self-loops).
        std::vector<unsigned> indegree(n, 0);
        for (const auto& e : resolved) ++indegree[e.toIndex];
        std::vector<std::size_t> order;
        order.reserve(n);
        std::vector<std::size_t> ready;
        for (std::size_t i = 0; i < n; ++i) if (!indegree[i]) ready.push_back(i);
        while (!ready.empty()) {
            const auto v = ready.back(); ready.pop_back();
            order.push_back(v);
            for (std::size_t p = outBegin[v]; p < outBegin[v + 1]; ++p) {
                const auto& e = resolved[outEdges[p]];
                if (--indegree[e.toIndex] == 0) ready.push_back(e.toIndex);
            }
        }
        if (order.size() != n) return reject(Problem::cycle);

        // arrival[i] = latency at this node's output, before any join
        // compensation added on its outgoing edges. A join first aligns its
        // incoming branches to their maximum, so arrival is branch-independent.
        std::vector<unsigned> arrival(n, 0);
        for (const auto v : order) {
            unsigned best = 0;
            for (std::size_t p = inBegin[v]; p < inBegin[v + 1]; ++p) {
                const auto& e = resolved[inEdges[p]];
                const unsigned branch = arrival[e.fromIndex];
                if (branch > best) best = branch;
            }
            // Hard latency counts for processing and creative nodes alike;
            // creativeDelay is never added. Passthrough declares no hard latency.
            const auto own = (nodes[v].bypassed || nodes[v].kind == NodeClass::passthrough)
                                 ? 0u : nodes[v].processingLatency;
            if (own > maxProcessingLatency - best) return reject(Problem::invalidLatency); // Overflow / bound.
            arrival[v] = best + own;
            plan.maxArrival_ = std::max(plan.maxArrival_, arrival[v]);
        }
        // Compensation per incoming edge of each multi-input node.
        for (std::size_t v = 0; v < n; ++v) {
            unsigned best = 0;
            for (std::size_t p = inBegin[v]; p < inBegin[v + 1]; ++p) {
                const auto& e = resolved[inEdges[p]];
                best = std::max(best, arrival[e.fromIndex]);
            }
            if (inCount[v] < 2) continue;
            for (std::size_t p = inBegin[v]; p < inBegin[v + 1]; ++p) {
                const auto& e = resolved[inEdges[p]];
                const unsigned c = best - arrival[e.fromIndex];
                if (c) plan.compensations_.push_back({e.from, e.to, c});
            }
        }
        std::sort(plan.compensations_.begin(), plan.compensations_.end(),
                  [](const Compensation& a, const Compensation& b) {
                      return a.to != b.to ? a.to < b.to : a.from < b.from; });
        plan.fromCompute_ = true;
        plan.legalEdges_ = edges;
        std::sort(plan.legalEdges_.begin(), plan.legalEdges_.end(),
                  [](const Edge& a, const Edge& b) {
                      return a.from != b.from ? a.from < b.from : a.to < b.to;
                  });
        plan.clock_ = clock;
        return plan;
    }

    // Holds the last accepted plan. A rejected or unallocatable candidate
    // never replaces it; allocation failure is reported as false instead
    // of escaping with the previous plan only accidentally preserved.
    class Holder {
    public:
        bool update(const std::vector<Node>& nodes, const std::vector<Edge>& edges) {
            try {
                auto next = compute(nodes, edges);
                if (!next.ok()) return false;
                current_ = std::move(next);
                return true;
            } catch (const std::bad_alloc&) {
                return false;
            }
        }
        const Plan* current() const noexcept { return current_ ? &*current_ : nullptr; }
    private:
        std::optional<Plan> current_;
    };
};

} // namespace fw
