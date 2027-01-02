// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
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
        bool ok() const noexcept { return problem_ == Problem::none && fromCompute_; }
        Problem problem() const noexcept { return problem_; }
        std::span<const Compensation> compensations() const noexcept { return compensations_; }
        unsigned maxArrival() const noexcept { return maxArrival_; }
        // Legal edges of the validated graph, including zero-compensation
        // edges. A legal edge with no entry has compensation 0.
        bool hasLegalEdge(unsigned from, unsigned to) const noexcept {
            for (const auto& e : legalEdges_) if (e.from == from && e.to == to) return true;
            return false;
        }
        Lookup compensationFor(unsigned from, unsigned to, unsigned& frames) const noexcept {
            if (!ok()) return Lookup::invalidPlan;
            if (!hasLegalEdge(from, to)) return Lookup::unknownEdge;
            frames = 0;
            for (const auto& c : compensations_)
                if (c.from == from && c.to == to) frames = c.frames;
            return Lookup::legal;
        }
    private:
        friend class LatencyAlignment;
        Plan() = default;
        Problem problem_ = Problem::none;
        std::vector<Compensation> compensations_;
        unsigned maxArrival_ = 0;
        bool fromCompute_ = false;
        std::vector<Edge> legalEdges_;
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
        const auto indexOf = [&](unsigned id) -> std::size_t {
            for (std::size_t i = 0; i < nodes.size(); ++i) if (nodes[i].id == id) return i;
            return nodes.size();
        };
        for (std::size_t i = 0; i < edges.size(); ++i) {
            if (indexOf(edges[i].from) >= nodes.size() || indexOf(edges[i].to) >= nodes.size())
                return reject(Problem::danglingEdge);
            for (std::size_t j = 0; j < i; ++j)
                if (edges[j].from == edges[i].from && edges[j].to == edges[i].to)
                    return reject(Problem::duplicateEdge);
        }

        // Kahn topological order; a short order means a cycle (incl. self-loops).
        std::vector<unsigned> indegree(nodes.size(), 0);
        for (const auto& e : edges) ++indegree[indexOf(e.to)];
        std::vector<std::size_t> order;
        order.reserve(nodes.size());
        std::vector<std::size_t> ready;
        for (std::size_t i = 0; i < nodes.size(); ++i) if (!indegree[i]) ready.push_back(i);
        while (!ready.empty()) {
            const auto v = ready.back(); ready.pop_back();
            order.push_back(v);
            for (const auto& e : edges) if (indexOf(e.from) == v && --indegree[indexOf(e.to)] == 0)
                ready.push_back(indexOf(e.to));
        }
        if (order.size() != nodes.size()) return reject(Problem::cycle);

        // arrival[i] = latency at this node's output, before any join
        // compensation added on its outgoing edges. A join first aligns its
        // incoming branches to their maximum, so arrival is branch-independent.
        std::vector<unsigned> arrival(nodes.size(), 0);
        for (const auto v : order) {
            unsigned best = 0;
            for (const auto& e : edges) {
                if (indexOf(e.to) != v) continue;
                const unsigned branch = arrival[indexOf(e.from)];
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
        for (std::size_t v = 0; v < nodes.size(); ++v) {
            unsigned best = 0; std::size_t inputs = 0;
            for (const auto& e : edges) if (indexOf(e.to) == v) { ++inputs; best = std::max(best, arrival[indexOf(e.from)]); }
            if (inputs < 2) continue;
            for (const auto& e : edges) if (indexOf(e.to) == v) {
                const unsigned c = best - arrival[indexOf(e.from)];
                if (c) plan.compensations_.push_back({e.from, e.to, c});
            }
        }
        std::sort(plan.compensations_.begin(), plan.compensations_.end(),
                  [](const Compensation& a, const Compensation& b) {
                      return a.to != b.to ? a.to < b.to : a.from < b.from; });
        plan.fromCompute_ = true;
        plan.legalEdges_ = edges;
        return plan;
    }

    // Holds the last accepted plan. A rejected candidate never replaces it.
    class Holder {
    public:
        bool update(const std::vector<Node>& nodes, const std::vector<Edge>& edges) {
            auto next = compute(nodes, edges);
            if (!next.ok()) return false;
            current_ = std::move(next);
            return true;
        }
        const Plan* current() const noexcept { return current_ ? &*current_ : nullptr; }
    private:
        std::optional<Plan> current_;
    };
};

} // namespace fw
