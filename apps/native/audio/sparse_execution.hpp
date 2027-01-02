// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
//
// Device-free sparse stereo block execution core (R&D only).
//
// What this is: the sample-execution half that sparse_admission.hpp
// deliberately omits. Admission decides whether a configured plan may
// exist; this header compiles an *already admitted, already Open* plan
// into a fixed, generation-bound table and synthesises stereo blocks
// from it. It is pre-limiter synthesis only: no limiter, no bus mode,
// no delay, no input processing, no devices, no I/O and no persistence.
// It is not linked into fw_mix or any host, and it does not change the
// production 8x8 matrix.
//
// Gate contract (reused, not redefined): an edge is compiled only when
// fw::levels(state) reports GateReason::Open for it at prepare time --
// stopped, disabled, input-muted, gain-at--60 (send off) and
// output-muted edges are excluded, never carried as quiet edges. A
// prepared plan therefore cannot leak through any gate that was closed
// when it was compiled. Gates that change afterwards advance the
// SparseState revision, so the plan's generation/token stop matching:
// process() rejects a stale plan instead of playing it, and the caller
// must re-prepare from the new state. Mute and stop never remove
// configured edges in admission; here they simply produce a plan with
// fewer (or zero) compiled edges.
//
// Prepare (control thread): validates the complete
// roster as presented -- the tier is one of the four kTierBudgets,
// channel kinds and uniqueness, display as a permutation of the roster,
// every edge input->output, unique, finite gain in [-60, 12] dB,
// fan-in <= budget.fanIn and total edges <= budget.edges -- then builds
// a fresh plan in a local fixed table and publishes it into the caller's
// plan only when every check passed. A rejected prepare leaves the
// previous plan untouched.
//
// Process (audio-path shape, allocation-free, no I/O): validates first
// and publishes nothing on failure -- the generation and token must
// match, input/output blocks must cover exactly the prepared roster by
// stable id (unknown, duplicate or missing ids reject), every block
// must share one frame count in [1, kMaxBlockFrames], and no input
// span may alias any output span or another span. Only then are the
// outputs zeroed and accumulated edge by edge. Failure returns false
// with every output byte untouched.
//
// Execution order (the real order, also used by the dense reference in
// the tests): outputs in roster-slot order; for each output, its
// incoming edges in input-roster-slot order; for each edge, frames in
// order. Each frame does out.add(in, {gain, gain}) with the linear
// gain precomputed once at prepare as float(pow(10, dB/20)).
//
// Resource bounds (no throughput is claimed or measured here):
//   roster <= 256 channels, edges <= 1024, block <= 8192 frames.
//   prepare: O(C*E + E log E) comparisons; the plan itself lives in
//     fixed arrays, with only levels()' scratch vector allocated.
//   process: <= edges*frames*2 multiply-adds, plus O((I+O)^2) span
//   overlap checks on the (<= 256) blocks; no heap, no locks, no I/O.
#include "audio/effects.hpp"         // fw::Frame
#include "audio/sparse_admission.hpp" // fw::SparseState, levels(), GateReason
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>

namespace fw::sparse_exec {

inline constexpr std::size_t kMaxInputs = 128;
inline constexpr std::size_t kMaxOutputs = 128;
inline constexpr std::size_t kMaxEdges = 1024;
inline constexpr std::size_t kMaxBlockFrames = 8192;
inline constexpr std::uint64_t kUnpreparedGeneration = 0;

struct CompiledEdge {
    std::uint32_t inputSlot = 0;  // Index into the plan's input roster.
    std::uint32_t outputSlot = 0; // Index into the plan's output roster.
    float gain = 0.0f;            // Linear stereo gain, precomputed at prepare.
};

// A block identified by the stable channel id from SparseState, never
// by display position, label or binding.
struct ChannelBlock {
    std::uint32_t id = 0;
    std::span<Frame> frames;
};
struct ConstChannelBlock {
    std::uint32_t id = 0;
    std::span<const Frame> frames;
};

class Plan {
public:
    Plan() = default;

    bool prepared() const noexcept { return prepared_; }
    std::uint64_t generation() const noexcept { return generation_; }
    std::uint64_t token() const noexcept { return token_; }
    int tier() const noexcept { return tier_; }
    std::size_t inputCount() const noexcept { return inputCount_; }
    std::size_t outputCount() const noexcept { return outputCount_; }
    std::size_t edgeCount() const noexcept { return edgeCount_; }
    bool matches(std::uint64_t generation, std::uint64_t expectedToken) const noexcept {
        return prepared_ && generation == generation_ && expectedToken == token_;
    }
    const std::array<std::uint32_t, kMaxInputs>& inputIds() const noexcept { return inputIds_; }
    const std::array<std::uint32_t, kMaxOutputs>& outputIds() const noexcept { return outputIds_; }
    const std::array<CompiledEdge, kMaxEdges>& edges() const noexcept { return edges_; }

private:
    friend bool prepare(const SparseState&, Plan&);
    friend std::optional<Plan> prepare(const SparseState&);
    friend bool process(const Plan&, std::uint64_t, std::uint64_t,
                        std::span<const ConstChannelBlock>, std::span<ChannelBlock>) noexcept;
    friend std::uint64_t tokenFor(const Plan&) noexcept;

    bool prepared_ = false;
    std::uint64_t generation_ = kUnpreparedGeneration;
    std::uint64_t token_ = 0;
    int tier_ = 0;
    std::size_t inputCount_ = 0;
    std::size_t outputCount_ = 0;
    std::size_t edgeCount_ = 0;
    std::array<std::uint32_t, kMaxInputs> inputIds_{};
    std::array<std::uint32_t, kMaxOutputs> outputIds_{};
    std::array<CompiledEdge, kMaxEdges> edges_{};
};

// FNV-1a over every value that defines the compiled plan. Two plans
// built from different revisions, rosters, gates or gains do not share
// a token, so a stale plan is detectable without consulting the state.
inline std::uint64_t tokenFor(const Plan& plan) noexcept {
    std::uint64_t hash = 14695981039346656037ULL;
    const auto mix = [&hash](std::uint64_t value) noexcept {
        hash ^= value;
        hash *= 1099511628211ULL;
    };
    const auto mixFloat = [&mix](float value) noexcept {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        mix(bits);
    };
    mix(static_cast<std::uint64_t>(plan.tier_));
    mix(plan.generation_);
    mix(static_cast<std::uint64_t>(plan.inputCount_));
    mix(static_cast<std::uint64_t>(plan.outputCount_));
    mix(static_cast<std::uint64_t>(plan.edgeCount_));
    for (std::size_t i = 0; i < plan.inputCount_; ++i) mix(plan.inputIds_[i]);
    for (std::size_t i = 0; i < plan.outputCount_; ++i) mix(plan.outputIds_[i]);
    for (std::size_t i = 0; i < plan.edgeCount_; ++i) {
        mix(plan.edges_[i].inputSlot);
        mix(plan.edges_[i].outputSlot);
        mixFloat(plan.edges_[i].gain);
    }
    return hash;
}

namespace detail {

inline bool spansOverlap(const void* a, std::size_t aCount, const void* b, std::size_t bCount) noexcept {
    if (aCount == 0 || bCount == 0 || a == nullptr || b == nullptr) return false;
    const auto aBegin = reinterpret_cast<std::uintptr_t>(a);
    const auto bBegin = reinterpret_cast<std::uintptr_t>(b);
    const auto aEnd = aBegin + aCount * sizeof(Frame);
    const auto bEnd = bBegin + bCount * sizeof(Frame);
    return aBegin < bEnd && bBegin < aEnd;
}

} // namespace detail

// Build a plan from `state` into `out` only if every validation passes.
// On any failure returns false and `out` is byte-for-byte unchanged, so
// a caller can keep processing with its previous plan.
inline bool prepare(const SparseState& state, Plan& out) {
    const std::optional<TierBudget> budget = tierBudget(state.tier());
    if (!budget || !(*budget == state.budget())) return false;

    // --- Roster: kinds, uniqueness, capacity, display permutation. ---
    std::array<std::uint32_t, kMaxInputs> inputIds{};
    std::array<std::uint32_t, kMaxOutputs> outputIds{};
    std::size_t inputCount = 0;
    std::size_t outputCount = 0;
    const auto& channels = state.channels();
    if (channels.size() > budget->inputs + budget->outputs) return false;
    for (const Channel& channel : channels) {
        if (channel.id == 0) return false;
        if (static_cast<std::uint8_t>(channel.kind) > static_cast<std::uint8_t>(ChannelKind::Output))
            return false;
        for (const Channel& other : channels)
            if (&other != &channel && other.id == channel.id) return false;
        if (channel.kind == ChannelKind::Input) {
            if (inputCount >= budget->inputs) return false;
            inputIds[inputCount++] = channel.id;
        } else {
            if (outputCount >= budget->outputs) return false;
            outputIds[outputCount++] = channel.id;
        }
    }
    if (state.display().size() != channels.size()) return false;
    for (const std::uint32_t id : state.display()) {
        bool seen = false;
        for (const Channel& channel : channels)
            if (channel.id == id) { seen = true; break; }
        if (!seen) return false;
    }
    for (std::size_t i = 0; i < state.display().size(); ++i)
        for (std::size_t j = i + 1; j < state.display().size(); ++j)
            if (state.display()[i] == state.display()[j]) return false;

    // --- Edges: direction, uniqueness, finite gain, tier budgets. ---
    const auto& edges = state.edges();
    if (edges.size() > budget->edges) return false;
    for (const Edge& edge : edges) {
        const Channel* source = nullptr;
        const Channel* target = nullptr;
        for (const Channel& channel : channels) {
            if (channel.id == edge.from) source = &channel;
            if (channel.id == edge.to) target = &channel;
        }
        if (!source || !target) return false;
        if (source->kind != ChannelKind::Input || target->kind != ChannelKind::Output) return false;
        if (!std::isfinite(edge.gain) || edge.gain < -60.0 || edge.gain > 12.0) return false;
        std::size_t fanIn = 0;
        for (const Edge& other : edges) {
            if (other.to == edge.to) ++fanIn;
            if (&other != &edge && other.from == edge.from && other.to == edge.to) return false;
        }
        if (fanIn > budget->fanIn) return false;
    }

    // --- Compile only edges levels() reports Open, in execution order:
    // output roster slot, then input roster slot. ---
    Plan plan;
    plan.tier_ = state.tier();
    plan.generation_ = state.revision();
    plan.inputIds_ = inputIds;
    plan.outputIds_ = outputIds;
    plan.inputCount_ = inputCount;
    plan.outputCount_ = outputCount;
    std::array<CompiledEdge, kMaxEdges> pending{};
    std::size_t pendingCount = 0;
    for (const GateLevel& level : levels(state)) {
        if (!level.open) continue;
        const Edge* edge = nullptr;
        for (const Edge& candidate : edges)
            if (candidate.from == level.from && candidate.to == level.to) { edge = &candidate; break; }
        if (!edge || pendingCount >= kMaxEdges) return false;
        std::size_t inputSlot = inputCount;
        std::size_t outputSlot = outputCount;
        for (std::size_t i = 0; i < inputCount; ++i)
            if (inputIds[i] == edge->from) inputSlot = i;
        for (std::size_t i = 0; i < outputCount; ++i)
            if (outputIds[i] == edge->to) outputSlot = i;
        if (inputSlot == inputCount || outputSlot == outputCount) return false;
        pending[pendingCount++] = CompiledEdge{static_cast<std::uint32_t>(inputSlot),
                                               static_cast<std::uint32_t>(outputSlot),
                                               static_cast<float>(std::pow(10.0, edge->gain / 20.0))};
    }
    std::sort(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(pendingCount),
              [](const CompiledEdge& a, const CompiledEdge& b) {
                  return a.outputSlot != b.outputSlot ? a.outputSlot < b.outputSlot
                                                      : a.inputSlot < b.inputSlot;
              });
    plan.edges_ = pending;
    plan.edgeCount_ = pendingCount;
    plan.token_ = tokenFor(plan);
    plan.prepared_ = true;
    out = std::move(plan);
    return true;
}

inline std::optional<Plan> prepare(const SparseState& state) {
    Plan plan;
    if (!prepare(state, plan)) return std::nullopt;
    return plan;
}

// Synthesise one block. Validates generation/token, roster identity,
// frame counts and aliasing before touching any output; on failure
// returns false and publishes nothing. On success every output is
// zeroed first, then accumulated in the documented execution order.
inline bool process(const Plan& plan, std::uint64_t generation, std::uint64_t token,
                    std::span<const ConstChannelBlock> inputs,
                    std::span<ChannelBlock> outputs) noexcept {
    if (!plan.matches(generation, token)) return false;
    if (inputs.size() != plan.inputCount_ || outputs.size() != plan.outputCount_) return false;
    if (inputs.empty() && outputs.empty()) return false;

    std::array<std::span<const Frame>, kMaxInputs> inputBySlot{};
    std::array<std::span<Frame>, kMaxOutputs> outputBySlot{};
    std::array<bool, kMaxInputs> inputSeen{};
    std::array<bool, kMaxOutputs> outputSeen{};
    std::size_t frames = 0;
    for (const ConstChannelBlock& block : inputs) {
        if (block.frames.empty() || block.frames.size() > kMaxBlockFrames) return false;
        std::size_t slot = plan.inputCount_;
        for (std::size_t i = 0; i < plan.inputCount_; ++i)
            if (plan.inputIds_[i] == block.id) slot = i;
        if (slot == plan.inputCount_ || inputSeen[slot]) return false;
        if (frames == 0) frames = block.frames.size();
        if (block.frames.size() != frames) return false;
        inputSeen[slot] = true;
        inputBySlot[slot] = block.frames;
    }
    for (const ChannelBlock& block : outputs) {
        if (block.frames.empty() || block.frames.size() > kMaxBlockFrames) return false;
        std::size_t slot = plan.outputCount_;
        for (std::size_t i = 0; i < plan.outputCount_; ++i)
            if (plan.outputIds_[i] == block.id) slot = i;
        if (slot == plan.outputCount_ || outputSeen[slot]) return false;
        if (frames == 0) frames = block.frames.size();
        if (block.frames.size() != frames) return false;
        outputSeen[slot] = true;
        outputBySlot[slot] = block.frames;
    }
    // Aliasing: no two spans at all may overlap (input/input, output/
    // output or input/output). Overlap would make the result depend on
    // visit order, so reject instead of guessing.
    std::array<const void*, kMaxInputs + kMaxOutputs> pointers{};
    std::array<std::size_t, kMaxInputs + kMaxOutputs> counts{};
    std::size_t pointerCount = 0;
    for (const ConstChannelBlock& block : inputs) {
        pointers[pointerCount] = block.frames.data();
        counts[pointerCount] = block.frames.size();
        ++pointerCount;
    }
    for (const ChannelBlock& block : outputs) {
        pointers[pointerCount] = block.frames.data();
        counts[pointerCount] = block.frames.size();
        ++pointerCount;
    }
    for (std::size_t i = 0; i < pointerCount; ++i)
        for (std::size_t j = i + 1; j < pointerCount; ++j)
            if (detail::spansOverlap(pointers[i], counts[i], pointers[j], counts[j])) return false;

    for (std::size_t i = 0; i < plan.outputCount_; ++i)
        for (Frame& frame : outputBySlot[i]) frame = Frame{};

    for (std::size_t i = 0; i < plan.edgeCount_; ++i) {
        const CompiledEdge& edge = plan.edges_[i];
        const Frame gainFrame{edge.gain, edge.gain};
        std::span<Frame> destination = outputBySlot[edge.outputSlot];
        const std::span<const Frame> source = inputBySlot[edge.inputSlot];
        for (std::size_t f = 0; f < frames; ++f) destination[f].add(source[f], gainFrame);
    }
    return true;
}

} // namespace fw::sparse_exec
