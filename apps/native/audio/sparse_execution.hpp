// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
//
// Device-free sparse stereo block execution core (R&D only).
//
// What this is: the sample-execution half that sparse_admission.hpp
// deliberately omits. Admission decides whether a configured plan may
// exist; this header compiles an *already admitted, already Open* plan
// into a fixed table and synthesises stereo blocks from it. It is
// pre-limiter synthesis only: no limiter, no bus mode, no delay, no
// input processing, no devices, no I/O and no persistence. It is not
// linked into fw_mix or any host, and it does not change the
// production 8x8 matrix.
//
// Ownership and authority -- read before using this header:
//   * Executor is the only public entry point. Its Plan type and the
//     build/run helpers are private nested types and private static
//     members, so no external code can name a Plan or invoke a build
//     or run entry point. There is no free prepare()/process() and
//     no way to hand process() a plan built elsewhere.
//   * Executor owns exactly one current Plan. process() accepts only
//     a Ticket issued by this Executor for its currently installed
//     generation.
//   * Every successful install() increments this Executor's own
//     generation by one. The generation never wraps: at UINT64_MAX a
//     further install fails and the current plan stays installed. The
//     instance counter is a saturating CAS: when instance ids run
//     out, new Executors get id 0 and their installs fail closed
//     instead of reusing an id. The SparseState revision is recorded
//     on the plan for reference only; two different states with the
//     same revision are distinct installs with distinct generations.
//   * A Ticket's instance id and generation are the authority. Its
//     fingerprint is a diagnostic FNV-1a digest of the compiled plan;
//     collisions are possible, so the fingerprint never authorises a
//     process by itself (a matching instance+generation already names
//     exactly one install, and the fingerprint is checked as a second
//     consistency test).
//   * This is NOT live permission control. A gate change in the
//     caller's SparseState does nothing until that state is installed
//     successfully. A failed install keeps the previous plan -- that
//     is not permission to ignore a later stop or mute: the caller
//     must install the newest trusted state again. The only guarantee
//     here is that process() never plays a plan whose ticket is no
//     longer current for this Executor.
//
// Gate contract (reused, not redefined): an edge is compiled only when
// fw::levels(state) reports GateReason::Open for it at install time --
// stopped, disabled, input-muted, gain-at--60 (send off) and
// output-muted edges are excluded, never carried as quiet edges. A
// freshly installed plan therefore cannot leak through any gate that
// was closed when it was installed. Mute and stop never remove
// configured edges in admission; here they produce a plan with fewer
// (or zero) compiled edges.
//
// Install (control thread, transactional): validates the complete
// roster as presented -- the tier is one of the four kTierBudgets,
// channel kinds and uniqueness, display as a permutation of the roster,
// every edge input->output, unique, finite gain in [-60, 12] dB,
// fan-in <= budget.fanIn and total edges <= budget.edges -- then builds
// a fresh plan in local fixed tables and publishes it only when every
// check passed. levels() may allocate its scratch vector; any
// exception during install is caught and reported as a failed install
// with the previous plan untouched.
//
// Process (audio-path shape, allocation-free, no I/O): validates first
// and publishes nothing on failure -- the ticket must be current for
// this Executor, input/output blocks must cover exactly the installed
// roster by stable id (unknown, duplicate or missing ids reject), every
// block must share one frame count in [1, kMaxBlockFrames], no two
// spans may alias, every input sample must be finite, and the
// float peak envelope (below) must stay finite at every step
// range. Only then are the outputs zeroed and accumulated edge by
// edge. Failure returns false with every output byte-identical to its
// pre-call contents.
//
// Sample and amplitude policy: pre-limiter is not a limiter. Finite
// input samples are summed exactly as Frame::add does, in float, with
// no clamping, scaling or NaN masking, and ordinary values above 1.0
// pass through unchanged. Non-finite input samples (NaN or +/-inf)
// are rejected before any output is touched. Because a finite input
// amplified by an Open gain could overflow float and hand a non-finite
// value to downstream stages, process() first replays, per output, a
// nonnegative float peak envelope in exactly the order and arithmetic
// of the accumulation below: for each incoming edge,
// env += (block peak |input|) * gain, in float, with a finite check
// after every step. The envelope dominates every frame's partial sum
// componentwise (float rounding is monotone and symmetric, and gains
// are positive), so a finite envelope is a strict guarantee the real
// accumulation stays finite. A double sum at or below float max would
// not prove that, because float rounding can push a partial sum over.
// The peak is taken over the whole block, so a single extreme frame
// anywhere rejects the block. A rejected block publishes nothing; a
// caller that needs such material must reduce gain or amplitude
// upstream -- this core never silently clamps it.
//
// Execution order (the real order, also used by the dense reference in
// the tests): outputs in roster-slot order; for each output, its
// incoming edges in input-roster-slot order; for each edge, frames in
// order. Each frame does out.add(in, {gain, gain}) with the linear
// gain precomputed once at install as float(pow(10, dB/20)).
//
// Resource bounds (no throughput is claimed or measured here):
//   roster <= 256 channels, edges <= 1024, block <= 8192 frames.
//   install: O(C^2 + E log C + E log E) comparisons on fixed arrays
//     (roster uniqueness is a bounded C^2 scan; edges are deduplicated
//     through a fixed 128x128 presence table and per-output fan-in
//     counters, not pairwise scans), plus levels()' scratch vector.
//   process: <= edges*frames*2 multiply-adds plus one finite/max scan
//     per input sample and one O(E) float envelope accumulation, plus
//     an in-place sort of the <= 256 non-empty block ranges
//     (O((I+O) log(I+O)) comparisons on the fixed stack array) and an
//     O(I+O) adjacency sweep; no heap, no locks, no I/O.
#include "audio/effects.hpp"         // fw::Frame
#include "audio/sparse_admission.hpp" // fw::SparseState, levels(), GateReason
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <utility>

namespace fw::sparse_exec {

inline constexpr std::size_t kMaxInputs = 128;
inline constexpr std::size_t kMaxOutputs = 128;
inline constexpr std::size_t kMaxEdges = 1024;
inline constexpr std::size_t kMaxBlockFrames = 8192;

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

// The only public entry point. Owns the current plan; see the header
// comment for the authority, generation and failure contract.
class Executor {
public:
    struct Ticket {
        std::uint64_t instance = 0;
        std::uint64_t generation = 0;
        std::uint64_t fingerprint = 0; // Diagnostic only; see header.
        bool operator==(const Ticket&) const = default;
    };

    Executor() : instanceId_(nextInstanceId()) {}
    Executor(const Executor&) = delete;
    Executor& operator=(const Executor&) = delete;
    Executor(Executor&&) = delete;
    Executor& operator=(Executor&&) = delete;

    bool installed() const noexcept { return installed_; }
    std::uint64_t generation() const noexcept { return generation_; }
    Ticket currentTicket() const noexcept {
        return Ticket{instanceId_, generation_, installed_ ? fingerprint_ : 0};
    }
    std::size_t edgeCount() const noexcept { return installed_ ? plan_.edgeCount : 0; }
    std::size_t inputCount() const noexcept { return installed_ ? plan_.inputCount : 0; }
    std::size_t outputCount() const noexcept { return installed_ ? plan_.outputCount : 0; }
    int tier() const noexcept { return installed_ ? plan_.tier : 0; }

    // Build a plan from `state` and, only on success, install it as the
    // current plan, incrementing this Executor's generation and
    // returning the new ticket. On any failure (including an exception
    // from levels()' scratch allocation) returns nullopt and the
    // current plan, generation and ticket are unchanged. Callers must
    // retry with the newest trusted state rather than treating a
    // failed install as permission to keep playing the old plan.
    std::optional<Ticket> install(const SparseState& state) noexcept {
        try {
            if (instanceId_ == 0) return std::nullopt; // Instance ids exhausted.
            if (generation_ == std::numeric_limits<std::uint64_t>::max()) return std::nullopt;
            Plan candidate;
            if (!buildPlan(state, candidate)) return std::nullopt;
            const std::uint64_t fingerprint = fingerprintFor(candidate);
            plan_ = std::move(candidate);
            fingerprint_ = fingerprint;
            ++generation_;
            installed_ = true;
            return currentTicket();
        } catch (...) {
            return std::nullopt;
        }
    }

    // Play one block only under a ticket for the currently installed
    // generation of this Executor. Stale, foreign-instance and
    // uninstalled tickets return false and publish nothing.
    bool process(const Ticket& expected, std::span<const ConstChannelBlock> inputs,
                 std::span<ChannelBlock> outputs) noexcept {
        if (!installed_ || expected.instance != instanceId_ ||
            expected.generation != generation_ || expected.fingerprint != fingerprint_)
            return false;
        return runProcess(plan_, inputs, outputs);
    }

private:
    // --- Everything below is private to Executor. No Plan type, no
    // build entry and no run entry is nameable from outside this class.

    struct CompiledEdge {
        std::uint32_t inputSlot = 0;  // Index into the plan's input roster.
        std::uint32_t outputSlot = 0; // Index into the plan's output roster.
        float gain = 0.0f;            // Linear stereo gain, precomputed at install.
    };

    struct Plan {
        bool prepared = false;
        int tier = 0;
        std::uint64_t sourceRevision = 0; // Reference only; never authority.
        std::size_t inputCount = 0;
        std::size_t outputCount = 0;
        std::size_t edgeCount = 0;
        std::array<std::uint32_t, kMaxInputs> inputIds{};
        std::array<std::uint32_t, kMaxOutputs> outputIds{};
        std::array<CompiledEdge, kMaxEdges> edges{};
    };

    struct IdSlot {
        std::uint32_t id = 0;
        std::uint32_t slot = 0;
    };

    // One non-empty block range for the fixed-array aliasing sweep.
    // Pointers are ordered only through std::less<const Frame*>,
    // never integer address arithmetic.
    struct SpanRange {
        const Frame* begin = nullptr;
        const Frame* end = nullptr;
    };

    // Diagnostic FNV-1a digest of the compiled plan. Collisions are
    // possible; this is not an authorisation token on its own.
    static std::uint64_t fingerprintFor(const Plan& plan) noexcept {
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
        mix(static_cast<std::uint64_t>(plan.tier));
        mix(plan.sourceRevision);
        mix(static_cast<std::uint64_t>(plan.inputCount));
        mix(static_cast<std::uint64_t>(plan.outputCount));
        mix(static_cast<std::uint64_t>(plan.edgeCount));
        for (std::size_t i = 0; i < plan.inputCount; ++i) mix(plan.inputIds[i]);
        for (std::size_t i = 0; i < plan.outputCount; ++i) mix(plan.outputIds[i]);
        for (std::size_t i = 0; i < plan.edgeCount; ++i) {
            mix(plan.edges[i].inputSlot);
            mix(plan.edges[i].outputSlot);
            mixFloat(plan.edges[i].gain);
        }
        return hash;
    }

    // Build a plan from `state` into `out` only if every validation
    // passes. `out` is a local draft owned by install(); nothing is
    // published on failure. May throw only through levels()' scratch
    // allocation, which install() catches.
    static bool buildPlan(const SparseState& state, Plan& out) {
        const std::optional<TierBudget> budget = tierBudget(state.tier());
        if (!budget || !(*budget == state.budget())) return false;

        // --- Roster: kinds, capacity, uniqueness (bounded C^2 scan). ---
        std::array<std::uint32_t, kMaxInputs> inputIds{};
        std::array<std::uint32_t, kMaxOutputs> outputIds{};
        std::size_t inputCount = 0;
        std::size_t outputCount = 0;
        const auto& channels = state.channels();
        if (channels.size() > budget->inputs + budget->outputs) return false;
        for (const SparseChannel& channel : channels) {
            if (channel.id == 0) return false;
            if (static_cast<std::uint8_t>(channel.kind) > static_cast<std::uint8_t>(ChannelKind::Output))
                return false;
            bool duplicate = false;
            for (std::size_t i = 0; i < inputCount; ++i) duplicate = duplicate || inputIds[i] == channel.id;
            for (std::size_t i = 0; i < outputCount; ++i) duplicate = duplicate || outputIds[i] == channel.id;
            if (duplicate) return false;
            if (channel.kind == ChannelKind::Input) {
                if (inputCount >= budget->inputs) return false;
                inputIds[inputCount++] = channel.id;
            } else {
                if (outputCount >= budget->outputs) return false;
                outputIds[outputCount++] = channel.id;
            }
        }
        // Display must be a permutation of the roster.
        if (state.display().size() != channels.size()) return false;
        {
            std::array<bool, kMaxInputs + kMaxOutputs> seen{};
            for (const std::uint32_t id : state.display()) {
                std::size_t slot = channels.size();
                for (std::size_t i = 0; i < channels.size(); ++i)
                    if (channels[i].id == id) slot = i;
                if (slot == channels.size() || seen[slot]) return false;
                seen[slot] = true;
            }
        }

        // Sorted (id, slot) tables: every later channel lookup is O(log C).
        std::array<IdSlot, kMaxInputs> sortedInputs{};
        std::array<IdSlot, kMaxOutputs> sortedOutputs{};
        for (std::size_t i = 0; i < inputCount; ++i)
            sortedInputs[i] = IdSlot{inputIds[i], static_cast<std::uint32_t>(i)};
        for (std::size_t i = 0; i < outputCount; ++i)
            sortedOutputs[i] = IdSlot{outputIds[i], static_cast<std::uint32_t>(i)};
        std::sort(sortedInputs.begin(), sortedInputs.begin() + static_cast<std::ptrdiff_t>(inputCount),
                  [](const IdSlot& a, const IdSlot& b) { return a.id < b.id; });
        std::sort(sortedOutputs.begin(), sortedOutputs.begin() + static_cast<std::ptrdiff_t>(outputCount),
                  [](const IdSlot& a, const IdSlot& b) { return a.id < b.id; });
        const auto findSlot = [](const auto& sorted, std::size_t count, std::uint32_t id) -> std::size_t {
            const auto it = std::lower_bound(
                sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(count), id,
                [](const IdSlot& entry, std::uint32_t value) { return entry.id < value; });
            if (it == sorted.begin() + static_cast<std::ptrdiff_t>(count) || it->id != id)
                return count; // Sentinel: not found.
            return it->slot;
        };

        // --- Edges: direction, gain, uniqueness and fan-in through a
        // fixed presence table and per-output counters. Slot presence
        // implies the right kind: the sorted tables are partitioned by
        // kind and ids are unique across the roster. ---
        const auto& edges = state.edges();
        if (edges.size() > budget->edges) return false;
        std::array<bool, kMaxInputs * kMaxOutputs> edgeSeen{};
        std::array<std::size_t, kMaxOutputs> fanIn{};
        std::array<std::uint32_t, kMaxEdges> edgeInputSlots{};
        std::array<std::uint32_t, kMaxEdges> edgeOutputSlots{};
        std::array<float, kMaxEdges> edgeGains{};
        for (std::size_t i = 0; i < edges.size(); ++i) {
            const Edge& edge = edges[i];
            const std::size_t inputSlot = findSlot(sortedInputs, inputCount, edge.from);
            const std::size_t outputSlot = findSlot(sortedOutputs, outputCount, edge.to);
            if (inputSlot == inputCount || outputSlot == outputCount) return false;
            if (!std::isfinite(edge.gain) || edge.gain < -60.0 || edge.gain > 12.0) return false;
            const std::size_t key = inputSlot * kMaxOutputs + outputSlot;
            if (edgeSeen[key]) return false;
            edgeSeen[key] = true;
            if (++fanIn[outputSlot] > budget->fanIn) return false;
            edgeInputSlots[i] = static_cast<std::uint32_t>(inputSlot);
            edgeOutputSlots[i] = static_cast<std::uint32_t>(outputSlot);
            edgeGains[i] = static_cast<float>(std::pow(10.0, edge.gain / 20.0));
        }

        // --- Compile only edges levels() reports Open. Build a fixed
        // openness table, then walk the validated edges once. ---
        std::array<bool, kMaxInputs * kMaxOutputs> open{};
        for (const GateLevel& level : levels(state)) {
            if (!level.open) continue;
            const std::size_t inputSlot = findSlot(sortedInputs, inputCount, level.from);
            const std::size_t outputSlot = findSlot(sortedOutputs, outputCount, level.to);
            if (inputSlot == inputCount || outputSlot == outputCount) return false;
            open[inputSlot * kMaxOutputs + outputSlot] = true;
        }
        Plan plan;
        plan.tier = state.tier();
        plan.sourceRevision = state.revision();
        plan.inputIds = inputIds;
        plan.outputIds = outputIds;
        plan.inputCount = inputCount;
        plan.outputCount = outputCount;
        std::array<CompiledEdge, kMaxEdges> pending{};
        std::size_t pendingCount = 0;
        for (std::size_t i = 0; i < edges.size(); ++i) {
            if (!open[edgeInputSlots[i] * kMaxOutputs + edgeOutputSlots[i]]) continue;
            if (pendingCount >= kMaxEdges) return false;
            pending[pendingCount++] = CompiledEdge{edgeInputSlots[i], edgeOutputSlots[i], edgeGains[i]};
        }
        std::sort(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(pendingCount),
                  [](const CompiledEdge& a, const CompiledEdge& b) {
                      return a.outputSlot != b.outputSlot ? a.outputSlot < b.outputSlot
                                                          : a.inputSlot < b.inputSlot;
                  });
        plan.edges = pending;
        plan.edgeCount = pendingCount;
        plan.prepared = true;
        out = std::move(plan);
        return true;
    }

    // Synthesise one block against an already-installed plan.
    // Validates everything before touching any output; failure
    // returns false and publishes nothing. See the header comment
    // for the sample and amplitude policy.
    static bool runProcess(const Plan& plan, std::span<const ConstChannelBlock> inputs,
                           std::span<ChannelBlock> outputs) noexcept {
        if (!plan.prepared) return false;
        if (inputs.size() != plan.inputCount || outputs.size() != plan.outputCount) return false;
        if (inputs.empty() && outputs.empty()) return false;

        std::array<std::span<const Frame>, kMaxInputs> inputBySlot{};
        std::array<std::span<Frame>, kMaxOutputs> outputBySlot{};
        std::array<bool, kMaxInputs> inputSeen{};
        std::array<bool, kMaxOutputs> outputSeen{};
        std::size_t frames = 0;
        for (const ConstChannelBlock& block : inputs) {
            if (block.frames.empty() || block.frames.size() > kMaxBlockFrames) return false;
            std::size_t slot = plan.inputCount;
            for (std::size_t i = 0; i < plan.inputCount; ++i)
                if (plan.inputIds[i] == block.id) slot = i;
            if (slot == plan.inputCount || inputSeen[slot]) return false;
            if (frames == 0) frames = block.frames.size();
            if (block.frames.size() != frames) return false;
            inputSeen[slot] = true;
            inputBySlot[slot] = block.frames;
        }
        for (const ChannelBlock& block : outputs) {
            if (block.frames.empty() || block.frames.size() > kMaxBlockFrames) return false;
            std::size_t slot = plan.outputCount;
            for (std::size_t i = 0; i < plan.outputCount; ++i)
                if (plan.outputIds[i] == block.id) slot = i;
            if (slot == plan.outputCount || outputSeen[slot]) return false;
            if (frames == 0) frames = block.frames.size();
            if (block.frames.size() != frames) return false;
            outputSeen[slot] = true;
            outputBySlot[slot] = block.frames;
        }
        // Finite-input policy and per-input block peaks in one scan:
        // reject before publishing anything. Peaks are float maxima
        // of |sample| per channel.
        std::array<Frame, kMaxInputs> inputPeak{};
        for (std::size_t slot = 0; slot < plan.inputCount; ++slot) {
            Frame peak{};
            for (const Frame& frame : inputBySlot[slot]) {
                if (!std::isfinite(frame.l) || !std::isfinite(frame.r)) return false;
                peak.l = std::max(peak.l, std::fabs(frame.l));
                peak.r = std::max(peak.r, std::fabs(frame.r));
            }
            inputPeak[slot] = peak;
        }
        // Nonnegative float peak envelope, replayed in exactly the
        // order and arithmetic of the accumulation below. The
        // envelope dominates every frame's |partial sum|
        // componentwise, so a finite check after each step is a
        // strict guarantee the real accumulation stays finite.
        std::array<Frame, kMaxOutputs> envelope{};
        for (std::size_t i = 0; i < plan.edgeCount; ++i) {
            const CompiledEdge& edge = plan.edges[i];
            Frame& env = envelope[edge.outputSlot];
            env.l += inputPeak[edge.inputSlot].l * edge.gain;
            env.r += inputPeak[edge.inputSlot].r * edge.gain;
            if (!std::isfinite(env.l) || !std::isfinite(env.r)) return false;
        }
        // Aliasing: no two spans at all may overlap. Overlap would
        // make the result depend on visit order, so reject instead.
        // Fixed stack ranges sorted by start pointer with std::less
        // (the same total order as before); a sweep carrying the
        // furthest end catches every overlap, including containment,
        // while half-open touching ranges stay disjoint. Same
        // rejection point as the former O(N^2) pair loop, now
        // O(N log N) comparisons with no heap allocation.
        std::array<SpanRange, kMaxInputs + kMaxOutputs> ranges{};
        std::size_t rangeCount = 0;
        for (const ConstChannelBlock& block : inputs) {
            if (block.frames.empty() || block.frames.data() == nullptr) continue;
            ranges[rangeCount++] = SpanRange{
                block.frames.data(), block.frames.data() + block.frames.size()};
        }
        for (const ChannelBlock& block : outputs) {
            if (block.frames.empty() || block.frames.data() == nullptr) continue;
            ranges[rangeCount++] = SpanRange{
                block.frames.data(), block.frames.data() + block.frames.size()};
        }
        if (rangeCount > 1) {
            const std::less<const Frame*> less;
            std::sort(ranges.begin(),
                      ranges.begin() + static_cast<std::ptrdiff_t>(rangeCount),
                      [&less](const SpanRange& a, const SpanRange& b) noexcept {
                          return less(a.begin, b.begin);
                      });
            const Frame* maxEnd = ranges[0].end;
            for (std::size_t i = 1; i < rangeCount; ++i) {
                if (less(ranges[i].begin, maxEnd)) return false;
                if (less(maxEnd, ranges[i].end)) maxEnd = ranges[i].end;
            }
        }

        for (std::size_t i = 0; i < plan.outputCount; ++i)
            for (Frame& frame : outputBySlot[i]) frame = Frame{};

        for (std::size_t i = 0; i < plan.edgeCount; ++i) {
            const CompiledEdge& edge = plan.edges[i];
            const Frame gainFrame{edge.gain, edge.gain};
            std::span<Frame> destination = outputBySlot[edge.outputSlot];
            const std::span<const Frame> source = inputBySlot[edge.inputSlot];
            for (std::size_t f = 0; f < frames; ++f) destination[f].add(source[f], gainFrame);
        }
        return true;
    }

    // Saturating instance allocation: hands out ids 1..UINT64_MAX via
    // CAS and returns 0 (the never-install sentinel) once exhausted,
    // rather than wrapping into ids already in use.
    static std::uint64_t nextInstanceId() noexcept {
        static std::atomic<std::uint64_t> counter{1};
        std::uint64_t current = counter.load(std::memory_order_relaxed);
        while (current != std::numeric_limits<std::uint64_t>::max()) {
            if (counter.compare_exchange_weak(current, current + 1, std::memory_order_relaxed))
                return current;
            // `current` now holds the freshly observed value; retry.
        }
        return 0;
    }

    std::uint64_t instanceId_ = 0;
    std::uint64_t generation_ = 0; // 0 = never installed; never wraps.
    std::uint64_t fingerprint_ = 0;
    bool installed_ = false;
    Plan plan_;
};

} // namespace fw::sparse_exec
