// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
//
// Sparse-routing admission fixture (device-free, header-only, R&D only).
//
// Source of the observable rules: tests/research/sparse-router.mjs
// (exercised by tests/sparse-routing-capacity.test.mjs and
// tests/sparse-routing-studio.test.mjs; see docs/sparse-routing-prototype.md
// and the P2 capacity section of docs/p2-interface-boundaries.md).
// Budgets below are copied exactly from the JS `tiers` table:
//
//   tier | inputs | outputs | edges | fan-in | history
//   -----+--------+---------+-------+--------+--------
//    16   |   16   |    16   |  128  |   8    |   4
//    32   |   32   |    32   |  256  |   8    |   6
//    64   |   64   |    64   |  512  |   8    |   8
//    128  |   128  |    128  | 1024  |   8    |  10
//
// edges = outputs x fanIn, so the configured edge count stays strictly
// below the dense inputs x outputs cell count at every tier (half at 16,
// a quarter at 32, an eighth at 64, a sixteenth at 128).
//
// This module is NOT production wiring: no devices, no audio samples, no
// timers, no network, no persistence, and no linkage against fw_mix. It
// models only what a future native admission layer would need to decide:
// whether a proposed set of configured sends may be admitted, atomically,
// against a tier budget. A configured route is not verified sound at a
// destination; gate reasons here are synthetic configuration gates only,
// never measurements.
//
// Immutable-state model: every operation takes a const SparseState and
// returns an AdmissionOutcome carrying a fresh state (or, on rejection,
// the input state byte-for-byte, with no revision advance). Inputs are
// never mutated. connectBatch builds one private draft and publishes it
// only if every edge validates; any failure drops the draft, so the
// previous valid plan survives untouched and can still be muted, stopped,
// or retried with a smaller batch.
//
// Receipts: every outcome carries a Receipt bound to the returned state's
// tier, revision and edge count. The receipt-guarded connectBatch overload
// accepts a batch only when the supplied receipt is current for the state
// it is presented against; a stale receipt (from an older revision, or
// with a mismatched edge count) is rejected with StaleReceipt and cannot
// advance or mutate the plan.
//
// Bounded state: channels, display order, edges and the retired-id log
// are all capped by the tier budget (retired ids never exceed
// inputs + outputs). A batch allocates only its single draft copy; there
// is no per-edge allocation and no unbounded growth.
//
// Deliberately not ported (JS-only or untrusted-input concerns with no
// native admission counterpart):
//   * JS string ids "c<N>" become numeric serial ids (N); the serial is
//     still monotonic and never reused, so identity stays orthogonal to
//     display order, labels and bindings.
//   * snapshot()/restore(): untrusted JSON record validation. An
//     immutable SparseState value is itself the snapshot; there is no
//     deserialisation path here to validate.
//   * createRollback()/undoRoutes(): the bounded history stack. The
//     `history` budget is kept in TierBudget for reference, but this
//     fixture has no rollback stack; stale-receipt rejection is the
//     native counterpart of the JS stale-roster undo check.
//   * edgeScans/channelScans metrics: research instrumentation, not
//     admission semantics.
//   * JS 'patch'/'kind'/'muted' rejections for untyped values: typed
//     C++ enums, bools and optional patches make them unrepresentable.
//   * Lexical "from>to" key ordering: levels() sorts numerically by
//     (from, to) so c10 never precedes c9.
//   * Unicode control characters in labels: cleanText strips ASCII
//     controls (< 0x20 and 0x7f), trims and truncates (label 40 bytes,
//     binding 260 bytes) as in the JS prototype.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fw {

enum class ChannelKind { Input, Output };

// Typed rejection codes, named after the JS RouteError codes they mirror.
enum class AdmissionError {
    None,
    Tier,            // unknown capacity tier
    BudgetInputs,    // input channel budget exhausted
    BudgetOutputs,   // output channel budget exhausted
    BudgetEdges,     // total edge budget, or per-output fan-in, exhausted
    UnknownChannel,  // dangling / unknown channel id
    UnknownEdge,     // disconnect / setEdge on a non-existent edge
    DuplicateEdge,   // edge already configured (including earlier in a batch)
    Direction,       // edge does not run input -> output
    Gain,            // send gain outside the finite [-60, 12] dB range
    Binding,         // binding longer than 260 bytes
    Order,           // display order is not a permutation of the channels
    StaleReceipt,    // receipt is not current for the presented state
    Serial,          // channel serial space exhausted
};

struct TierBudget {
    int tier = 16;
    std::size_t inputs = 16;
    std::size_t outputs = 16;
    std::size_t edges = 128;
    std::size_t fanIn = 8;
    std::size_t history = 4;
    bool operator==(const TierBudget&) const = default;
};

inline constexpr int kDefaultTier = 16;

// Copied exactly from the `tiers` table in tests/research/sparse-router.mjs.
inline constexpr std::array<TierBudget, 4> kTierBudgets{{
    TierBudget{16, 16, 16, 128, 8, 4},
    TierBudget{32, 32, 32, 256, 8, 6},
    TierBudget{64, 64, 64, 512, 8, 8},
    TierBudget{128, 128, 128, 1024, 8, 10},
}};

inline std::optional<TierBudget> tierBudget(int tier) {
    for (const TierBudget& budget : kTierBudgets)
        if (budget.tier == tier) return budget;
    return std::nullopt;
}

struct SparseChannel {
    std::uint32_t id = 0; // Stable serial id (JS "c<id>"); never reused.
    ChannelKind kind = ChannelKind::Input;
    std::string label;
    std::string binding; // Synthetic binding text only; never a device identity.
    bool muted = false;
    bool operator==(const SparseChannel&) const = default;
};

struct Edge {
    std::uint32_t from = 0; // Input channel id.
    std::uint32_t to = 0;   // Output channel id.
    double gain = 0.0;      // dB, validated to the finite [-60, 12] range.
    bool enabled = true;
    bool operator==(const Edge&) const = default;
};

struct SendRequest {
    std::uint32_t from = 0;
    std::uint32_t to = 0;
    double gain = 0.0;
    bool operator==(const SendRequest&) const = default;
};

struct EdgePatch {
    std::optional<double> gain = std::nullopt;
    std::optional<bool> enabled = std::nullopt;
};

struct ChannelPatch {
    std::optional<std::string> label = std::nullopt;
    std::optional<std::string> binding = std::nullopt;
};

// A receipt binds one admission outcome to the plan it produced. Presenting
// a receipt issued for an older revision (or with a different edge count)
// to a guarded admission is a stale-receipt rejection, never a mutation.
struct Receipt {
    int tier = kDefaultTier;
    std::uint64_t revision = 0;
    std::uint32_t edgeCount = 0;
    bool operator==(const Receipt&) const = default;
};

enum class GateReason { Stopped, Disconnected, Muted, SendOff, BusMuted, Open };

struct GateLevel {
    std::uint32_t from = 0;
    std::uint32_t to = 0;
    GateReason reason = GateReason::Stopped;
    bool open = false;
    double level = 0.0; // Synthetic configured-send multiplier, not a measurement.
    bool operator==(const GateLevel&) const = default;
};

struct Summary {
    int tier = kDefaultTier;
    bool stopped = true;
    std::size_t channels = 0;
    std::size_t inputs = 0;
    std::size_t outputs = 0;
    std::size_t edges = 0;
    std::size_t open = 0;
    // Counts indexed by static_cast<std::size_t>(GateReason).
    std::array<std::size_t, 6> byReason{};
    std::uint64_t revision = 0;
};

struct AdmissionOutcome; // Defined below; friend declarations need the name.

class SparseState {
public:
    SparseState() : budget_(kTierBudgets.front()) {}
    explicit SparseState(TierBudget budget) : budget_(budget) {}

    int tier() const noexcept { return budget_.tier; }
    const TierBudget& budget() const noexcept { return budget_; }
    std::uint64_t revision() const noexcept { return revision_; }
    std::uint32_t nextSerial() const noexcept { return nextSerial_; }
    bool stopped() const noexcept { return stopped_; }
    std::size_t edgeCount() const noexcept { return edges_.size(); }
    const std::vector<SparseChannel>& channels() const noexcept { return channels_; }
    const std::vector<std::uint32_t>& display() const noexcept { return display_; }
    const std::vector<Edge>& edges() const noexcept { return edges_; }
    const std::vector<std::uint32_t>& retired() const noexcept { return retired_; }

    bool operator==(const SparseState&) const = default;

    // Mutating helpers, used only on a private draft copy inside the free
    // functions below. Each bumps the revision exactly once on success and
    // leaves the draft untouched on failure, except appendSendInPlace,
    // which leaves the batch's single revision advance to connectBatch.
    AdmissionError addChannelInPlace(ChannelKind kind, std::string label,
                                     std::string binding, std::uint32_t& outId);
    AdmissionError removeChannelInPlace(std::uint32_t id);
    AdmissionError renameChannelInPlace(std::uint32_t id, std::string label);
    AdmissionError reassignChannelInPlace(std::uint32_t id, const ChannelPatch& patch);
    AdmissionError reorderChannelsInPlace(std::span<const std::uint32_t> order);
    AdmissionError appendSendInPlace(const SendRequest& request);
    AdmissionError disconnectInPlace(std::uint32_t from, std::uint32_t to);
    AdmissionError setEdgeInPlace(std::uint32_t from, std::uint32_t to, const EdgePatch& patch);
    AdmissionError setMutedInPlace(std::uint32_t id, bool muted);
    void advanceRevision() noexcept { ++revision_; }

private:
    friend AdmissionOutcome createRouter(int);
    friend AdmissionOutcome addChannel(const SparseState&, ChannelKind, std::string, std::string);
    friend AdmissionOutcome removeChannel(const SparseState&, std::uint32_t);
    friend AdmissionOutcome renameChannel(const SparseState&, std::uint32_t, std::string);
    friend AdmissionOutcome reassignChannel(const SparseState&, std::uint32_t, const ChannelPatch&);
    friend AdmissionOutcome reorderChannels(const SparseState&, std::span<const std::uint32_t>);
    friend AdmissionOutcome connectBatch(const SparseState&, std::span<const SendRequest>);
    friend AdmissionOutcome connectBatch(const SparseState&, std::span<const SendRequest>, const Receipt&);
    friend AdmissionOutcome disconnect(const SparseState&, std::uint32_t, std::uint32_t);
    friend AdmissionOutcome setEdge(const SparseState&, std::uint32_t, std::uint32_t, const EdgePatch&);
    friend AdmissionOutcome setMuted(const SparseState&, std::uint32_t, bool);
    friend AdmissionOutcome stop(const SparseState&);
    friend AdmissionOutcome start(const SparseState&);

    const SparseChannel* findChannel(std::uint32_t id) const noexcept;
    SparseChannel* findChannelMut(std::uint32_t id) noexcept;
    const Edge* findEdge(std::uint32_t from, std::uint32_t to) const noexcept;
    std::size_t fanInCount(std::uint32_t to) const noexcept;
    std::size_t countKind(ChannelKind kind) const noexcept;

    TierBudget budget_{};
    std::uint32_t nextSerial_ = 1; // Monotonic; ids are never reused.
    bool stopped_ = true;          // A router starts stopped, as in Studio.
    std::uint64_t revision_ = 0;
    std::vector<SparseChannel> channels_;              // Bounded by inputs + outputs.
    std::vector<std::uint32_t> display_;         // Same ids as channels_, in display order.
    std::vector<Edge> edges_;                    // Bounded by budget_.edges.
    std::vector<std::uint32_t> retired_;         // Bounded by inputs + outputs.
};

struct AdmissionOutcome {
    bool ok = false;
    AdmissionError error = AdmissionError::None;
    SparseState state; // On failure: the unchanged input state.
    Receipt receipt;   // Bound to `state` (its tier, revision and edge count).
};

namespace detail {

inline std::string cleanText(std::string value, std::size_t maxBytes) {
    std::string cleaned;
    cleaned.reserve(std::min(value.size(), maxBytes));
    for (const unsigned char ch : value) {
        if (ch < 0x20 || ch == 0x7f) continue; // Strip ASCII control characters.
        cleaned.push_back(static_cast<char>(ch));
    }
    const std::size_t first = cleaned.find_first_not_of(' ');
    if (first == std::string::npos) return {};
    const std::size_t last = cleaned.find_last_not_of(' ');
    cleaned = cleaned.substr(first, last - first + 1);
    if (cleaned.size() > maxBytes) cleaned.resize(maxBytes);
    const std::size_t end = cleaned.find_last_not_of(' ');
    if (end == std::string::npos) return {};
    cleaned.resize(end + 1);
    return cleaned;
}

inline bool validGain(double gain) noexcept {
    return std::isfinite(gain) && gain >= -60.0 && gain <= 12.0;
}

inline Receipt receiptFor(const SparseState& state) {
    return Receipt{state.tier(), state.revision(),
                   static_cast<std::uint32_t>(state.edgeCount())};
}

inline AdmissionOutcome failure(const SparseState& state, AdmissionError error) {
    return AdmissionOutcome{false, error, state, receiptFor(state)};
}

inline AdmissionOutcome success(SparseState draft) {
    const Receipt receipt = receiptFor(draft); // Before the move empties the draft.
    return AdmissionOutcome{true, AdmissionError::None, std::move(draft), receipt};
}

// Synthetic gate precedence, mirroring edgeReason() in the JS prototype:
// stopped > edge disabled > source muted > gain at -60 (send off) >
// destination muted > open. Mute and stop never remove configured edges.
inline GateReason gateReasonFor(const SparseState& state, const Edge& edge) {
    if (state.stopped()) return GateReason::Stopped;
    if (!edge.enabled) return GateReason::Disconnected;
    for (const SparseChannel& channel : state.channels())
        if (channel.id == edge.from && channel.muted) return GateReason::Muted;
    if (edge.gain <= -60.0) return GateReason::SendOff;
    for (const SparseChannel& channel : state.channels())
        if (channel.id == edge.to && channel.muted) return GateReason::BusMuted;
    return GateReason::Open;
}

} // namespace detail

inline bool isCurrentReceipt(const SparseState& state, const Receipt& receipt) {
    return receipt.tier == state.tier() && receipt.revision == state.revision() &&
           receipt.edgeCount == state.edgeCount();
}

inline AdmissionOutcome createRouter(int tier = kDefaultTier) {
    const std::optional<TierBudget> budget = tierBudget(tier);
    if (!budget) {
        // Fail closed: return the default empty plan marked as a Tier
        // rejection; callers must check ok before using state.
        return detail::failure(SparseState{}, AdmissionError::Tier);
    }
    return detail::success(SparseState(*budget));
}

inline AdmissionOutcome addChannel(const SparseState& state, ChannelKind kind,
                                   std::string label = "", std::string binding = "") {
    SparseState draft = state;
    std::uint32_t id = 0;
    const AdmissionError error =
        draft.addChannelInPlace(kind, std::move(label), std::move(binding), id);
    if (error != AdmissionError::None) return detail::failure(state, error);
    return detail::success(std::move(draft));
}

inline AdmissionOutcome removeChannel(const SparseState& state, std::uint32_t id) {
    SparseState draft = state;
    const AdmissionError error = draft.removeChannelInPlace(id);
    if (error != AdmissionError::None) return detail::failure(state, error);
    return detail::success(std::move(draft));
}

inline AdmissionOutcome renameChannel(const SparseState& state, std::uint32_t id,
                                      std::string label) {
    SparseState draft = state;
    const AdmissionError error = draft.renameChannelInPlace(id, std::move(label));
    if (error != AdmissionError::None) return detail::failure(state, error);
    return detail::success(std::move(draft));
}

inline AdmissionOutcome reassignChannel(const SparseState& state, std::uint32_t id,
                                        const ChannelPatch& patch) {
    SparseState draft = state;
    const AdmissionError error = draft.reassignChannelInPlace(id, patch);
    if (error != AdmissionError::None) return detail::failure(state, error);
    return detail::success(std::move(draft));
}

inline AdmissionOutcome reorderChannels(const SparseState& state,
                                        std::span<const std::uint32_t> order) {
    SparseState draft = state;
    const AdmissionError error = draft.reorderChannelsInPlace(order);
    if (error != AdmissionError::None) return detail::failure(state, error);
    return detail::success(std::move(draft));
}

inline AdmissionOutcome connectBatch(const SparseState& state,
                                     std::span<const SendRequest> requests) {
    // Pre-check the remaining edge budget before touching a draft, as in JS.
    if (requests.size() > state.budget().edges - state.edgeCount())
        return detail::failure(state, AdmissionError::BudgetEdges);
    if (requests.empty()) return detail::success(state); // No revision advance.
    SparseState draft = state;
    for (const SendRequest& request : requests) {
        const AdmissionError error = draft.appendSendInPlace(request);
        if (error != AdmissionError::None) return detail::failure(state, error);
    }
    draft.advanceRevision(); // One revision for the whole batch, or none.
    return detail::success(std::move(draft));
}

// Receipt-guarded admission: a stale receipt cannot advance or mutate the
// plan. Use the receipt from the most recent outcome for this state.
inline AdmissionOutcome connectBatch(const SparseState& state,
                                     std::span<const SendRequest> requests,
                                     const Receipt& expected) {
    if (!isCurrentReceipt(state, expected))
        return detail::failure(state, AdmissionError::StaleReceipt);
    return connectBatch(state, requests);
}

inline AdmissionOutcome connect(const SparseState& state, std::uint32_t from,
                                std::uint32_t to, double gain = 0.0) {
    const std::array<SendRequest, 1> requests{SendRequest{from, to, gain}};
    return connectBatch(state, requests);
}

inline AdmissionOutcome disconnect(const SparseState& state, std::uint32_t from,
                                   std::uint32_t to) {
    SparseState draft = state;
    const AdmissionError error = draft.disconnectInPlace(from, to);
    if (error != AdmissionError::None) return detail::failure(state, error);
    return detail::success(std::move(draft));
}

inline AdmissionOutcome setEdge(const SparseState& state, std::uint32_t from,
                                std::uint32_t to, const EdgePatch& patch) {
    SparseState draft = state;
    const AdmissionError error = draft.setEdgeInPlace(from, to, patch);
    if (error != AdmissionError::None) return detail::failure(state, error);
    return detail::success(std::move(draft));
}

inline AdmissionOutcome setMuted(const SparseState& state, std::uint32_t id, bool muted) {
    SparseState draft = state;
    const AdmissionError error = draft.setMutedInPlace(id, muted);
    if (error != AdmissionError::None) return detail::failure(state, error);
    return detail::success(std::move(draft));
}

// Stop and start are explicit, idempotent mutations orthogonal to topology:
// they close/restore every gate without touching configured edges.
inline AdmissionOutcome stop(const SparseState& state) {
    if (state.stopped()) return detail::success(state);
    SparseState draft = state;
    draft.stopped_ = true;
    draft.advanceRevision();
    return detail::success(std::move(draft));
}

inline AdmissionOutcome start(const SparseState& state) {
    if (!state.stopped()) return detail::success(state);
    SparseState draft = state;
    draft.stopped_ = false;
    draft.advanceRevision();
    return detail::success(std::move(draft));
}

// One gate row per configured edge, sorted numerically by (from, to).
inline std::vector<GateLevel> levels(const SparseState& state) {
    std::vector<Edge> edges = state.edges();
    std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) {
        return a.from != b.from ? a.from < b.from : a.to < b.to;
    });
    std::vector<GateLevel> result;
    result.reserve(edges.size());
    for (const Edge& edge : edges) {
        const GateReason reason = detail::gateReasonFor(state, edge);
        const bool open = reason == GateReason::Open;
        result.push_back(GateLevel{edge.from, edge.to, reason, open,
                                   open ? std::pow(10.0, edge.gain / 20.0) : 0.0});
    }
    return result;
}

inline Summary summarize(const SparseState& state) {
    Summary summary;
    summary.tier = state.tier();
    summary.stopped = state.stopped();
    summary.channels = state.channels().size();
    summary.edges = state.edgeCount();
    summary.revision = state.revision();
    for (const SparseChannel& channel : state.channels())
        if (channel.kind == ChannelKind::Input) ++summary.inputs;
    summary.outputs = summary.channels - summary.inputs;
    for (const Edge& edge : state.edges()) {
        const GateReason reason = detail::gateReasonFor(state, edge);
        ++summary.byReason[static_cast<std::size_t>(reason)];
        if (reason == GateReason::Open) ++summary.open;
    }
    return summary;
}

// --- SparseState in-place draft helpers (free functions above own the
// immutable boundary; these mutate a draft copy only). ---
inline const SparseChannel* SparseState::findChannel(std::uint32_t id) const noexcept {
    for (const SparseChannel& channel : channels_)
        if (channel.id == id) return &channel;
    return nullptr;
}

inline SparseChannel* SparseState::findChannelMut(std::uint32_t id) noexcept {
    for (SparseChannel& channel : channels_)
        if (channel.id == id) return &channel;
    return nullptr;
}

inline const Edge* SparseState::findEdge(std::uint32_t from, std::uint32_t to) const noexcept {
    for (const Edge& edge : edges_)
        if (edge.from == from && edge.to == to) return &edge;
    return nullptr;
}

inline std::size_t SparseState::fanInCount(std::uint32_t to) const noexcept {
    std::size_t count = 0;
    for (const Edge& edge : edges_)
        if (edge.to == to) ++count;
    return count;
}

inline std::size_t SparseState::countKind(ChannelKind kind) const noexcept {
    std::size_t count = 0;
    for (const SparseChannel& channel : channels_)
        if (channel.kind == kind) ++count;
    return count;
}

inline AdmissionError SparseState::addChannelInPlace(ChannelKind kind, std::string label,
                                                     std::string binding,
                                                     std::uint32_t& outId) {
    const std::size_t capacity =
        kind == ChannelKind::Input ? budget_.inputs : budget_.outputs;
    if (countKind(kind) >= capacity)
        return kind == ChannelKind::Input ? AdmissionError::BudgetInputs
                                          : AdmissionError::BudgetOutputs;
    if (nextSerial_ == 0) return AdmissionError::Serial; // Exhausted sentinel.
    const std::uint32_t id = nextSerial_;
    nextSerial_ = id == std::numeric_limits<std::uint32_t>::max() ? 0 : id + 1;
    SparseChannel channel;
    channel.id = id;
    channel.kind = kind;
    channel.label = detail::cleanText(std::move(label), 40);
    channel.binding = detail::cleanText(std::move(binding), 260);
    channels_.push_back(std::move(channel));
    display_.push_back(id);
    outId = id;
    ++revision_;
    return AdmissionError::None;
}

inline AdmissionError SparseState::removeChannelInPlace(std::uint32_t id) {
    if (!findChannel(id)) return AdmissionError::UnknownChannel;
    edges_.erase(std::remove_if(edges_.begin(), edges_.end(),
                                [id](const Edge& edge) {
                                    return edge.from == id || edge.to == id;
                                }),
                 edges_.end());
    channels_.erase(std::remove_if(channels_.begin(), channels_.end(),
                                   [id](const SparseChannel& channel) { return channel.id == id; }),
                    channels_.end());
    display_.erase(std::remove(display_.begin(), display_.end(), id), display_.end());
    // Bounded retired log: keep only the most recent inputs + outputs ids.
    if (retired_.size() >= budget_.inputs + budget_.outputs) retired_.erase(retired_.begin());
    retired_.push_back(id);
    ++revision_;
    return AdmissionError::None;
}

inline AdmissionError SparseState::renameChannelInPlace(std::uint32_t id, std::string label) {
    SparseChannel* channel = findChannelMut(id);
    if (!channel) return AdmissionError::UnknownChannel;
    channel->label = detail::cleanText(std::move(label), 40);
    ++revision_;
    return AdmissionError::None;
}

inline AdmissionError SparseState::reassignChannelInPlace(std::uint32_t id,
                                                          const ChannelPatch& patch) {
    SparseChannel* channel = findChannelMut(id);
    if (!channel) return AdmissionError::UnknownChannel;
    if (patch.binding && patch.binding->size() > 260) return AdmissionError::Binding;
    if (patch.label) channel->label = detail::cleanText(*patch.label, 40);
    if (patch.binding) channel->binding = detail::cleanText(*patch.binding, 260);
    ++revision_;
    return AdmissionError::None;
}

inline AdmissionError SparseState::reorderChannelsInPlace(std::span<const std::uint32_t> order) {
    if (order.size() != channels_.size()) return AdmissionError::Order;
    std::vector<std::uint32_t> seen;
    seen.reserve(order.size());
    for (const std::uint32_t id : order) {
        if (!findChannel(id) || std::find(seen.begin(), seen.end(), id) != seen.end())
            return AdmissionError::Order;
        seen.push_back(id);
    }
    display_.assign(order.begin(), order.end());
    ++revision_;
    return AdmissionError::None;
}

inline AdmissionError SparseState::appendSendInPlace(const SendRequest& request) {
    const SparseChannel* source = findChannel(request.from);
    const SparseChannel* target = findChannel(request.to);
    if (!source || !target) return AdmissionError::UnknownChannel;
    if (source->kind != ChannelKind::Input || target->kind != ChannelKind::Output)
        return AdmissionError::Direction;
    if (findEdge(request.from, request.to)) return AdmissionError::DuplicateEdge;
    if (!detail::validGain(request.gain)) return AdmissionError::Gain;
    if (fanInCount(request.to) >= budget_.fanIn) return AdmissionError::BudgetEdges;
    edges_.push_back(Edge{request.from, request.to, request.gain, true});
    return AdmissionError::None;
}

inline AdmissionError SparseState::disconnectInPlace(std::uint32_t from, std::uint32_t to) {
    const auto it = std::find_if(edges_.begin(), edges_.end(), [from, to](const Edge& edge) {
        return edge.from == from && edge.to == to;
    });
    if (it == edges_.end()) return AdmissionError::UnknownEdge;
    edges_.erase(it);
    ++revision_;
    return AdmissionError::None;
}

inline AdmissionError SparseState::setEdgeInPlace(std::uint32_t from, std::uint32_t to,
                                                  const EdgePatch& patch) {
    Edge* edge = nullptr;
    for (Edge& candidate : edges_)
        if (candidate.from == from && candidate.to == to) { edge = &candidate; break; }
    if (!edge) return AdmissionError::UnknownEdge;
    if (patch.gain && !detail::validGain(*patch.gain)) return AdmissionError::Gain;
    if (patch.gain) edge->gain = *patch.gain;
    if (patch.enabled) edge->enabled = *patch.enabled;
    ++revision_;
    return AdmissionError::None;
}

inline AdmissionError SparseState::setMutedInPlace(std::uint32_t id, bool muted) {
    SparseChannel* channel = findChannelMut(id);
    if (!channel) return AdmissionError::UnknownChannel;
    channel->muted = muted;
    ++revision_;
    return AdmissionError::None;
}

} // namespace fw
