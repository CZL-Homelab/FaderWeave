// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Per-listener provenance for the fixed five-input Interview probe.
// Header-only, device-free and sample-free: it models only which synthetic
// input bits may reach a listener, and a per-listener frame clock with
// generation / reset rules. No OS headers, no string-based identity and
// no audio samples enter this model. Source identity is the explicit
// InputId enum below; a display name can never authorize a route.
#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <optional>

namespace fw::listener_provenance {

inline constexpr unsigned kInputCount = 5;
inline constexpr unsigned kListenerCount = 4;
inline constexpr unsigned kMaxNodes = 16;
inline constexpr unsigned kInputMask = (1u << kInputCount) - 1u; // 0x1f

// Fixed probe provenance. Values are the bit positions in every mask.
enum class InputId : unsigned {
    HostMic = 0,
    PhoneMic = 1,
    TabletMic = 2,
    ObsReturn = 3,
    PlayerTrack = 4,
};

inline constexpr unsigned inputBit(InputId input) noexcept {
    return 1u << static_cast<unsigned>(input);
}

// Only the fixed voice inputs may trigger a duck detector. The OBS return
// is unverified and the player track is not a voice; neither may become a
// trigger even when a listener exclusion mask leaves them observable.
inline constexpr unsigned kVoiceMask =
    inputBit(InputId::HostMic) | inputBit(InputId::PhoneMic) |
    inputBit(InputId::TabletMic);

inline constexpr bool isValidListener(unsigned listener) noexcept {
    return listener >= 1 && listener <= kListenerCount;
}

// Exclusion table for the fixed probe (listeners are one-based):
//   L1 {}                       L3 {TabletMic, PlayerTrack}
//   L2 {PlayerTrack}            L4 {ObsReturn, PlayerTrack}
// A listener outside 1..4 has no exclusion: report no value so callers
// fail closed instead of silently treating it as unexcluded.
inline std::optional<unsigned> excludedMaskFor(unsigned listener) noexcept {
    switch (listener) {
    case 1: return 0u;
    case 2: return inputBit(InputId::PlayerTrack);
    case 3: return inputBit(InputId::TabletMic) | inputBit(InputId::PlayerTrack);
    case 4: return inputBit(InputId::ObsReturn) | inputBit(InputId::PlayerTrack);
    default: return std::nullopt;
    }
}

struct ListenerConfig {
    unsigned listener = 0; // One-based, 1..4.
    bool probe = false;    // Trusted only when explicitly true.
    bool rehearsal = false; // Trusted only when explicitly true.
};

inline constexpr bool isTrusted(const ListenerConfig& config) noexcept {
    return isValidListener(config.listener) && config.probe && config.rehearsal;
}

enum class NodeKind : unsigned {
    Sum = 0,    // Two inputs, OR of audio / triggers / blocked.
    Delay = 1,  // One input, passthrough of audio / triggers / blocked.
    Shared = 2, // One input; closes (zeroes) when any input is blocked.
    Duck = 3,   // One target input plus a key; audio only from the target.
    Meter = 4,  // One input, terminal only: never a source for anything.
};

inline constexpr bool isValidKind(NodeKind kind) noexcept {
    const unsigned value = static_cast<unsigned>(kind);
    return value <= static_cast<unsigned>(NodeKind::Meter);
}

inline constexpr unsigned arityOf(NodeKind kind) noexcept {
    switch (kind) {
    case NodeKind::Sum: return 2;
    case NodeKind::Delay: return 1;
    case NodeKind::Shared: return 1;
    case NodeKind::Duck: return 1; // Plus the separate key source.
    case NodeKind::Meter: return 1;
    default: return 0;
    }
}

// A node input (or a duck key): either a fixed probe input by enum, or
// another graph node by numeric id. Never a name or string.
struct Source {
    bool fromNode = false;
    unsigned nodeId = 0;
    InputId input = InputId::HostMic;

    static constexpr Source fromInput(InputId id) noexcept {
        Source source;
        source.input = id;
        return source;
    }
    static constexpr Source node(unsigned id) noexcept {
        Source source;
        source.fromNode = true;
        source.nodeId = id;
        return source;
    }
};

struct Node {
    unsigned id = 0; // Unique, 0..15.
    NodeKind kind = NodeKind::Sum;
    std::array<Source, 2> inputs{};
    unsigned inputCount = 0; // Must equal arityOf(kind).
    Source key{};
    bool hasKey = false; // True exactly for Duck nodes.

    static constexpr Node sum(unsigned id, Source a, Source b) noexcept {
        Node node;
        node.id = id;
        node.kind = NodeKind::Sum;
        node.inputs = {a, b};
        node.inputCount = 2;
        return node;
    }
    static constexpr Node delay(unsigned id, Source source) noexcept {
        Node node;
        node.id = id;
        node.kind = NodeKind::Delay;
        node.inputs = {source, Source{}};
        node.inputCount = 1;
        return node;
    }
    static constexpr Node shared(unsigned id, Source source) noexcept {
        Node node;
        node.id = id;
        node.kind = NodeKind::Shared;
        node.inputs = {source, Source{}};
        node.inputCount = 1;
        return node;
    }
    static constexpr Node duck(unsigned id, Source target, Source keySource) noexcept {
        Node node;
        node.id = id;
        node.kind = NodeKind::Duck;
        node.inputs = {target, Source{}};
        node.inputCount = 1;
        node.key = keySource;
        node.hasKey = true;
        return node;
    }
    static constexpr Node meter(unsigned id, Source source) noexcept {
        Node node;
        node.id = id;
        node.kind = NodeKind::Meter;
        node.inputs = {source, Source{}};
        node.inputCount = 1;
        return node;
    }
};

struct Graph {
    std::array<Node, kMaxNodes> nodes{};
    unsigned count = 0; // Must be <= kMaxNodes for a trace to be valid.

    bool add(Node node) noexcept {
        if (count >= kMaxNodes) return false;
        nodes[count++] = node;
        return true;
    }
};

struct TraceResult {
    bool valid = false; // False: fail closed, all other fields are empty.
    unsigned audio = 0;
    unsigned triggers = 0;
    std::array<unsigned, kMaxNodes> closed{};
    unsigned closedCount = 0; // Number of valid entries in closed[].

    bool isValid() const noexcept { return valid; }
};

namespace detail {

// Saturating process-wide owner allocation: hands out ids 1..UINT64_MAX-1
// via CAS and returns 0 (never issued) once exhausted, so an owner id is
// never reused for another instance. Called only from constructors.
inline std::uint64_t nextOwnerId() noexcept {
    static std::atomic<std::uint64_t> counter{1};
    std::uint64_t current = counter.load(std::memory_order_relaxed);
    while (current != std::numeric_limits<std::uint64_t>::max()) {
        if (counter.compare_exchange_weak(current, current + 1, std::memory_order_relaxed))
            return current;
    }
    return 0;
}

struct Evaluation {
    unsigned audio = 0;
    unsigned triggers = 0;
    bool blocked = false;
};

struct Evaluator {
    const Graph& graph;
    const std::array<int, kMaxNodes>& indexById;
    const unsigned openMask;
    const unsigned excluded;
    const unsigned voicesMask; // Open, non-excluded voice inputs only.
    std::array<Evaluation, kMaxNodes> eval{};
    std::array<unsigned char, kMaxNodes> state{}; // 0 unseen, 1 visiting, 2 done.
    std::array<unsigned, kMaxNodes> closed{};
    unsigned closedCount = 0;
    bool failed = false;

    Evaluation sourceValue(const Source& source) noexcept {
        if (!source.fromNode) {
            const unsigned bit = inputBit(source.input);
            // Open in the caller mask and not excluded, or blocked.
            if ((openMask & bit) != 0 && (excluded & bit) == 0) return Evaluation{bit, 0, false};
            return Evaluation{0, 0, true};
        }
        const int position = indexById[source.nodeId];
        if (position < 0) {
            failed = true;
            return {};
        }
        // A meter is terminal only: it can never feed audio or a key.
        if (graph.nodes[static_cast<unsigned>(position)].kind == NodeKind::Meter) {
            failed = true;
            return {};
        }
        return evaluate(static_cast<unsigned>(position));
    }

    Evaluation evaluate(unsigned position) noexcept {
        if (state[position] == 2) return eval[position];
        if (state[position] == 1) { // Cycle, including through a key.
            failed = true;
            return {};
        }
        state[position] = 1;
        const Node& node = graph.nodes[position];
        Evaluation result{};
        for (unsigned i = 0; i < node.inputCount; ++i) {
            const Evaluation part = sourceValue(node.inputs[i]);
            if (failed) return {};
            result.audio |= part.audio;
            result.triggers |= part.triggers;
            result.blocked = result.blocked || part.blocked;
        }
        if (node.kind == NodeKind::Duck) {
            // Audio comes only from the target input (the single input
            // above). The key is a dependency, never a summand, and an
            // inactive target cannot retain a detector.
            const Evaluation keyPart = sourceValue(node.key);
            if (failed) return {};
            result.blocked = result.blocked || keyPart.blocked;
            if (result.audio != 0) result.triggers |= keyPart.audio & voicesMask;
        }
        if (node.kind == NodeKind::Shared && result.blocked) {
            // A premixed return cannot be separated: close the whole
            // branch, record the node, and keep blocked propagating.
            result.audio = 0;
            result.triggers = 0;
            if (closedCount < kMaxNodes) closed[closedCount++] = node.id;
        }
        state[position] = 2;
        eval[position] = result;
        return result;
    }
};

} // namespace detail

// Pure dependency trace. Takes the graph by const reference and never
// mutates it. Any invalid input yields an empty, invalid result:
// no partial result is ever returned.
inline TraceResult traceGraph(const Graph& graph, const ListenerConfig& config,
                              unsigned openMask, unsigned output) noexcept {
    TraceResult invalid{};
    if (!isTrusted(config) || openMask > kInputMask || graph.count > kMaxNodes) return invalid;
    const std::optional<unsigned> excluded = excludedMaskFor(config.listener);
    if (!excluded.has_value()) return invalid;

    std::array<int, kMaxNodes> indexById;
    indexById.fill(-1);
    for (unsigned i = 0; i < graph.count; ++i) {
        const Node& node = graph.nodes[i];
        if (node.id > 15 || indexById[node.id] != -1) return invalid; // Duplicate / out of range.
        indexById[node.id] = static_cast<int>(i);
    }
    if (output > 15 || indexById[output] < 0) return invalid; // Missing output node.

    const auto validSource = [&](const Source& source) noexcept {
        if (source.fromNode) return source.nodeId <= 15 && indexById[source.nodeId] >= 0;
        return static_cast<unsigned>(source.input) < kInputCount;
    };
    for (unsigned i = 0; i < graph.count; ++i) {
        const Node& node = graph.nodes[i];
        if (!isValidKind(node.kind) || node.inputCount != arityOf(node.kind)) return invalid;
        if (node.hasKey != (node.kind == NodeKind::Duck)) return invalid;
        for (unsigned j = 0; j < node.inputCount; ++j)
            if (!validSource(node.inputs[j])) return invalid;
        if (node.kind == NodeKind::Duck && !validSource(node.key)) return invalid;
    }

    detail::Evaluator evaluator{graph, indexById, openMask, *excluded,
                                openMask & ~*excluded & kVoiceMask};
    for (unsigned i = 0; i < graph.count; ++i) {
        if (evaluator.failed) return invalid;
        evaluator.evaluate(i); // Visit every node: disconnected cycles fail too.
    }
    if (evaluator.failed) return invalid;
    if (graph.nodes[static_cast<unsigned>(indexById[output])].kind == NodeKind::Meter) return invalid;

    TraceResult result;
    result.valid = true;
    const detail::Evaluation& out = evaluator.eval[static_cast<unsigned>(indexById[output])];
    result.audio = out.audio;
    result.triggers = out.triggers;
    result.closed = evaluator.closed;
    result.closedCount = evaluator.closedCount;
    return result;
}

inline TraceResult trace(const Graph& graph, const ListenerConfig& config,
                         unsigned openMask, unsigned output) noexcept {
    return traceGraph(graph, config, openMask, output);
}

// Per-listener frame clock. One clock belongs to one listener and one
// trusted probe/rehearsal configuration. begin() and reset() both start
// a NEW generation: nextFrame returns to 0 and every accepted-frame and
// closed-history entry from the previous generation is discarded, so
// stale history can never leak into a new generation.
//
// A generation scalar alone is not a ticket: two independent clocks can
// both begin at generation 1. Each clock therefore owns a process-wide,
// never-reused owner id (saturating allocation; exhaustion fails closed),
// and begin()/reset() return a Ticket binding both owner and generation.
// query() and accept() require this clock's current ticket, so a foreign
// owner's ticket or an old generation ticket is refused without recording
// or advancing state. The checks are scalar-only with no lock or
// allocation. Copying or moving would duplicate the live owner,
// generation, frame position and history, so the clock is single-owner
// and cannot be cloned or moved.
class ListenerClock {
public:
    struct Ticket {
        std::uint64_t owner = 0;      // Issuing clock; 0 = unissued/exhausted.
        std::uint64_t generation = 0; // 0 = never begun.
        bool valid() const noexcept { return owner != 0 && generation != 0; }
        bool operator==(const Ticket&) const = default;
    };

    ListenerClock(unsigned listener, bool probe, bool rehearsal) noexcept
        : owner_(detail::nextOwnerId()), listener_(listener), probe_(probe), rehearsal_(rehearsal) {}
    ListenerClock(const ListenerClock&) = delete;
    ListenerClock& operator=(const ListenerClock&) = delete;
    ListenerClock(ListenerClock&&) = delete;
    ListenerClock& operator=(ListenerClock&&) = delete;

    unsigned listener() const noexcept { return listener_; }
    bool probe() const noexcept { return probe_; }
    bool rehearsal() const noexcept { return rehearsal_; }
    bool trusted() const noexcept { return isTrusted(config()); }
    ListenerConfig config() const noexcept { return ListenerConfig{listener_, probe_, rehearsal_}; }

    std::uint64_t generation() const noexcept { return generation_; }
    std::uint64_t nextFrame() const noexcept { return nextFrame_; }
    bool active() const noexcept { return active_; }
    bool hasAccepted() const noexcept { return hasAccepted_; }
    unsigned lastAcceptedMask() const noexcept { return lastAcceptedMask_; }
    std::uint64_t acceptedRanges() const noexcept { return acceptedRanges_; }
    const std::array<unsigned, kMaxNodes>& closedHistory() const noexcept { return closedHistory_; }
    unsigned closedHistoryCount() const noexcept { return closedHistoryCount_; }

    Ticket begin() noexcept {
        if (owner_ == 0 ||
            generation_ == std::numeric_limits<std::uint64_t>::max()) {
            // Owner or generation space exhausted: fail closed, no new ticket.
            active_ = false;
            return Ticket{};
        }
        ++generation_;
        active_ = true;
        nextFrame_ = 0;
        hasAccepted_ = false;
        lastAcceptedMask_ = 0;
        acceptedRanges_ = 0;
        closedHistoryCount_ = 0;
        closedHistory_.fill(0);
        return Ticket{owner_, generation_};
    }

    Ticket reset() noexcept { return begin(); }

    // Accept only a contiguous, in-order, non-duplicate, non-empty range
    // for this clock's current ticket. A foreign owner ticket, a stale
    // generation ticket or any refusal leaves state untouched.
    bool accept(const Ticket& ticket, std::uint64_t firstFrame, std::uint64_t count,
                unsigned inputMask) noexcept {
        if (!active_ || !trusted() || !ticket.valid() ||
            ticket.owner != owner_ || ticket.generation != generation_ ||
            count == 0 || inputMask > kInputMask) return false;
        if (firstFrame != nextFrame_) return false; // Gap, backward or duplicate.
        if (count > std::numeric_limits<std::uint64_t>::max() - firstFrame) return false; // Overflow.
        nextFrame_ = firstFrame + count;
        lastAcceptedMask_ = inputMask;
        hasAccepted_ = true;
        ++acceptedRanges_;
        return true;
    }

    // Trace tied to this clock's current ticket. A foreign owner ticket,
    // a stale generation ticket, an unbegun clock, or an untrusted
    // configuration fails closed with an empty, invalid result and
    // records nothing. Only a valid trace records its closed nodes into
    // this generation's history.
    TraceResult query(const Ticket& ticket, const Graph& graph, unsigned openMask,
                      unsigned output) noexcept {
        if (!active_ || !ticket.valid() || ticket.owner != owner_ ||
            ticket.generation != generation_ || !trusted()) return TraceResult{};
        TraceResult result = traceGraph(graph, config(), openMask, output);
        if (!result.valid) return result;
        for (unsigned i = 0; i < result.closedCount; ++i) {
            bool seen = false;
            for (unsigned j = 0; j < closedHistoryCount_; ++j) seen = seen || closedHistory_[j] == result.closed[i];
            if (!seen && closedHistoryCount_ < kMaxNodes) closedHistory_[closedHistoryCount_++] = result.closed[i];
        }
        return result;
    }

private:
    std::uint64_t owner_ = 0; // Assigned once; never reused; 0 = exhausted.
    unsigned listener_ = 0;
    bool probe_ = false;
    bool rehearsal_ = false;
    std::uint64_t generation_ = 0;
    std::uint64_t nextFrame_ = 0;
    bool active_ = false;
    bool hasAccepted_ = false;
    unsigned lastAcceptedMask_ = 0;
    std::uint64_t acceptedRanges_ = 0;
    std::array<unsigned, kMaxNodes> closedHistory_{};
    unsigned closedHistoryCount_ = 0;
};

} // namespace fw::listener_provenance
