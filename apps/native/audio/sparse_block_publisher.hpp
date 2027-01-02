// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
//
// Sparse block publisher: the device-free, offline caller boundary
// above fw::sparse_gate::SessionGate.
//
// R&D only. This header is NOT production wiring: it opens no devices,
// files, timers, threads or network, is linked into no host, and
// changes neither Executor's nor SessionGate's public API. It is the
// first layer that owns output buffers and decides publication.
//
// The gap this layer closes (and only this gap):
//   SessionGate::process() writes straight into the caller's output
//   buffers and reports the outcome only as a bool. It guarantees a
//   rejected call leaves those buffers byte-identical -- which is
//   exactly the hazard at a caller that ignores the return value: the
//   previous block's samples are still sitting there, indistinguishable
//   from a fresh block, ready to be published a second time. No gate
//   test can fix that, because the gate has no sink and no buffer of
//   its own. This publisher moves the publication decision into one
//   place, with buffers only it can touch:
//
//     * bind() (control path) submits a trusted proposal through the
//       privately owned SessionGate and, only on success, fixes the
//       roster and frame count for the lifetime of that binding and
//       preallocates one flat scratch block for all outputs. The
//       scratch is allocated once per shape change, never per block.
//     * render() (block path) validates the caller's input shape
//       against the bound roster, poisons the scratch with a
//       distinctive sentinel, and calls SessionGate::process() into
//       the scratch. The sink is invoked ONLY when that call returns
//       true. On any rejection the sink is not called at all, so no
//       stale sample can be published by accident -- the caller has
//       no buffer of its own to forward, and the scratch still holds
//       only the sentinel, never the previous block.
//     * A stop or mute under a NEW control version is not a
//       rejection: it installs a zero- or fewer-edge plan, process()
//       succeeds, and the sink receives the synthesised silence (or
//       the still-legal tracks) as a normal published block. Silence
//       produced by a new ticket is published; rejection publishes
//       nothing. The two must never be conflated.
//     * A failed, stale or shape-invalid bind unbinds the publisher
//       (the gate has already revoked the old ticket), so the next
//       render reports unbound and publishes nothing until an
//       explicit new-version bind succeeds.
//
// Publication contract for BlockSink implementations:
//   publish() is called synchronously, exactly once per accepted
//   block, with spans into the publisher's scratch. The sink must
//   copy or consume the samples before returning; it must not retain
//   the spans, because the next render poisons and overwrites the
//   same storage. publish() must not throw (render() is noexcept).
//   Returning false reports sink_rejected: the block was rendered
//   but not published, and the next render poisons the scratch again.
//
// Single-owner / non-concurrency constraint, inherited from
// SessionGate: exactly one control owner calls bind()/unbind();
// render() must not run concurrently with bind(), unbind() or
// another render(). No locks, atomics or I/O are added here.
//
// Binding authority: a controlVersion alone does not identify a
// binding across publisher instances, and local roster ids are
// reassigned by every conversion (the same local ids can name a
// different external roster after a rebind). Each publisher
// therefore owns a process-wide, never-reused saturating owner id
// (assigned once at construction; exhaustion fails closed), and
// currentTicket() issues (owner, binding controlVersion) only while
// a bind is in force. render() requires that exact ticket: a
// missing, foreign-owner, stale or unbind/late ticket is rejected
// with stale_ticket, publishes nothing and poisons the scratch.
// A successful new bind (including stop or mute) advances the
// version and invalidates the previous ticket. Unknown-source
// proposals and shape/plan failures leave the publisher unbound,
// so no ticket is current until a newer successful bind.
//
// Bounds (from Executor): roster <= 128 inputs + 128 outputs,
// block <= 8192 frames. Render performs no heap allocation once
// bound (the input/output view vectors are pre-sized at bind);
// poisoning and validation are O(outputs * frames + inputs^2).
#include "audio/listener_provenance.hpp" // nextOwnerId (shared owner allocator)
#include "audio/sparse_session_gate.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace fw::sparse_publish {

// Sentinel every scratch frame is filled with before a render is
// attempted and whenever the publisher unbinds. A rejected render
// leaves the scratch exactly like this -- never with old audio --
// so a leaked scratch pointer can only ever expose an obvious
// non-audio marker, not a replayable block.
inline constexpr Frame kPoisonSentinel{12345.0f, -12345.0f};

// The only publication channel. See the header contract: consume or
// copy synchronously, never retain the spans, never throw.
struct BlockSink {
    virtual ~BlockSink() = default;
    virtual bool publish(std::span<const fw::sparse_exec::ChannelBlock> outputs) noexcept = 0;
};

enum class PublishStatus : unsigned {
    published,      // Gate accepted and the sink accepted the block.
    unbound,        // No successful bind is in force; sink not called.
    stale_ticket,   // Missing, foreign, stale or unbound binding ticket; sink not called.
    shape_mismatch, // Inputs do not match the bound roster/frame count; sink not called.
    gate_rejected,  // SessionGate::process() returned false; sink not called.
    sink_rejected,  // Gate accepted but the sink declined; not published.
};

struct PublishResult {
    PublishStatus status = PublishStatus::unbound;
    std::size_t frames = 0; // Bound frame count when the gate accepted the block; 0 otherwise.
    bool published() const noexcept { return status == PublishStatus::published; }
    bool operator==(const PublishResult&) const = default;
};

struct BindResult {
    bool ok = false;
    bool shapeValid = false; // Frames and roster acceptable to the publisher.
    // Gate error when shapeValid && !ok; none for a shape failure.
    fw::sparse_gate::GateError error = fw::sparse_gate::GateError::none;
    std::uint64_t controlVersion = 0; // Version presented in this call.
    std::uint64_t highestControlVersion = 0; // Gate high-water mark after this call.
    bool operator==(const BindResult&) const = default;
};

class BlockPublisher {
public:
    struct Ticket {
        std::uint64_t owner = 0;   // Issuing publisher; 0 = unissued/exhausted.
        std::uint64_t version = 0; // Control version of the successful bind.
        bool valid() const noexcept { return owner != 0 && version != 0; }
        bool operator==(const Ticket&) const = default;
    };

    BlockPublisher() noexcept
        : owner_(fw::listener_provenance::detail::nextOwnerId()) {}
    BlockPublisher(const BlockPublisher&) = delete;
    BlockPublisher& operator=(const BlockPublisher&) = delete;
    BlockPublisher(BlockPublisher&&) = delete;
    BlockPublisher& operator=(BlockPublisher&&) = delete;

    // Control path: submit `state` through the owned SessionGate
    // under an explicit strictly increasing controlVersion (the
    // gate's sole ordering authority) and fix the output shape to
    // `frames` frames per bound channel. On success the scratch is
    // (re)allocated only if the roster or frame count changed.
    // On any failure -- invalid shape, stale version, unknown
    // source or invalid plan -- the publisher unbinds: the old
    // ticket is already revoked by the gate, and render() publishes
    // nothing until a new-version bind succeeds. Never allocates
    // per block; may allocate only when the shape changes.
    BindResult bind(const SparseState& state, std::uint64_t controlVersion,
                    std::size_t frames,
                    fw::sparse_gate::ControlSource source =
                        fw::sparse_gate::ControlSource::TrustedControl) {
        std::vector<std::uint32_t> inputIds;
        std::vector<std::uint32_t> outputIds;
        if (!extractRoster(state, inputIds, outputIds) ||
            frames == 0 || frames > fw::sparse_exec::kMaxBlockFrames) {
            unbind();
            return BindResult{false, false, fw::sparse_gate::GateError::none,
                              controlVersion, gate_.highestControlVersion()};
        }
        if (owner_ == 0) {
            // Owner id exhausted: fail closed without submitting or
            // consuming a control version.
            unbind();
            return BindResult{false, true, fw::sparse_gate::GateError::invalid_plan,
                              controlVersion, gate_.highestControlVersion()};
        }
        fw::sparse_gate::SubmitResult submitted =
            gate_.submitTrusted(state, controlVersion, source);
        if (!submitted.ok) {
            unbind();
            return BindResult{false, true, submitted.error, submitted.controlVersion,
                              submitted.highestControlVersion};
        }
        adoptShape(std::move(inputIds), std::move(outputIds), frames);
        bindingVersion_ = submitted.controlVersion;
        bound_ = true;
        poisonScratch();
        return BindResult{true, true, fw::sparse_gate::GateError::none,
                          submitted.controlVersion, submitted.highestControlVersion};
    }

    // Drop the binding and poison the scratch. The gate itself is
    // untouched; a later render reports unbound until bind() succeeds.
    void unbind() noexcept {
        bound_ = false;
        bindingVersion_ = 0;
        frames_ = 0;
        inputIds_.clear();
        outputIds_.clear();
        inputViews_.clear();
        outputViews_.clear();
        poisonScratch(); // Keep the preallocated storage, drop its contents.
    }

    bool bound() const noexcept { return bound_; }
    std::size_t frames() const noexcept { return bound_ ? frames_ : 0; }
    std::span<const std::uint32_t> inputIds() const noexcept { return inputIds_; }
    std::span<const std::uint32_t> outputIds() const noexcept { return outputIds_; }
    // Publishable authorisation: a binding is in force and its gate ticket
    // is still current. Explicit unbind() or an unknown-source proposal
    // drops the binding even when the gate ticket itself is untouched.
    bool authorized() const noexcept { return bound_ && gate_.authorized(); }
    // Owner-bound ticket of the current successful bind, or an invalid
    // default ticket when unbound/unauthorised. render() accepts only
    // this exact ticket; a ticket from before a rebind, unbind or
    // failure (or from another publisher) is refused.
    Ticket currentTicket() const noexcept {
        if (!bound_ || owner_ == 0 || bindingVersion_ == 0 || !gate_.authorized())
            return Ticket{};
        return Ticket{owner_, bindingVersion_};
    }
    std::uint64_t highestControlVersion() const noexcept {
        return gate_.highestControlVersion();
    }
    const SparseState* savedState() const noexcept { return gate_.savedState(); }

    // One bound output's scratch, in roster order, for inspection
    // (tests, diagnostics). Empty when unbound or out of range.
    // Read-only: the only mutable publication path is render().
    std::span<const Frame> scratchOutput(std::size_t outputSlot) const noexcept {
        if (!bound_ || outputSlot >= outputViews_.size() || outputViews_[outputSlot].frames.empty())
            return {};
        return outputViews_[outputSlot].frames;
    }

    // Block path: render one block from the caller's input spans into
    // the preallocated scratch and publish it through `sink` only if
    // the owned gate accepts the block under its current ticket.
    // Every rejection returns a non-published status, calls no sink
    // and leaves the scratch sentinel-filled. A successful render
    // fully overwrites the scratch (Executor zeroes before
    // accumulating), so a reused buffer never leaks a previous block.
    // The caller must present the owner-bound ticket issued by the
    // bind() it is rendering for. A missing, foreign, stale or
    // unbound ticket, a shape mismatch, and a gate rejection all call
    // no sink and leave the scratch sentinel-filled.
    PublishResult render(const Ticket& expectedTicket,
                         std::span<const fw::sparse_exec::ConstChannelBlock> inputs,
                         BlockSink& sink) noexcept {
        if (!bound_) {
            poisonScratch();
            return PublishResult{PublishStatus::unbound, 0};
        }
        // Poison first: if the ticket, shape or gate rejects below,
        // Executor leaves the outputs byte-identical -- which must
        // mean sentinel, not the previous block. Only a successful
        // process() may replace the sentinel with this block's samples.
        poisonScratch();
        if (!expectedTicket.valid() || expectedTicket.owner != owner_ ||
            expectedTicket.version != bindingVersion_)
            return PublishResult{PublishStatus::stale_ticket, 0};
        if (!shapeMatches(inputs))
            return PublishResult{PublishStatus::shape_mismatch, 0};
        const std::optional<fw::sparse_exec::Executor::Ticket> gateTicket = gate_.currentTicket();
        if (!gateTicket) return PublishResult{PublishStatus::gate_rejected, 0};
        if (!gate_.process(*gateTicket, inputViews_, outputViews_))
            return PublishResult{PublishStatus::gate_rejected, 0};
        if (!sink.publish(outputViews_))
            return PublishResult{PublishStatus::sink_rejected, frames_};
        return PublishResult{PublishStatus::published, frames_};
    }

private:
    // Roster in SparseState channel order, split by kind. Rejects an
    // empty side or a duplicate id (admission already prevents both;
    // this keeps bind() total for any SparseState value).
    static bool extractRoster(const SparseState& state,
                              std::vector<std::uint32_t>& inputIds,
                              std::vector<std::uint32_t>& outputIds) {
        inputIds.clear();
        outputIds.clear();
        for (const SparseChannel& channel : state.channels()) {
            if (channel.id == 0) return false;
            std::vector<std::uint32_t>& target =
                channel.kind == ChannelKind::Input ? inputIds : outputIds;
            for (const std::uint32_t id : target)
                if (id == channel.id) return false;
            target.push_back(channel.id);
        }
        return !inputIds.empty() && !outputIds.empty() &&
               inputIds.size() <= fw::sparse_exec::kMaxInputs &&
               outputIds.size() <= fw::sparse_exec::kMaxOutputs;
    }

    // Preallocate (only when the shape actually changes) and rebuild
    // the fixed output views over the flat scratch. inputViews_ is
    // pre-sized here and refilled by span assignment per render.
    void adoptShape(std::vector<std::uint32_t> inputIds,
                    std::vector<std::uint32_t> outputIds, std::size_t frames) {
        const bool sameShape = bound_ && inputIds_ == inputIds && outputIds_ == outputIds &&
                               frames_ == frames;
        if (!sameShape) {
            inputIds_ = std::move(inputIds);
            outputIds_ = std::move(outputIds);
            frames_ = frames;
            scratch_.resize(outputIds_.size() * frames_);
            outputViews_.assign(outputIds_.size(), fw::sparse_exec::ChannelBlock{});
            for (std::size_t slot = 0; slot < outputIds_.size(); ++slot)
                outputViews_[slot] = fw::sparse_exec::ChannelBlock{
                    outputIds_[slot],
                    std::span<Frame>(scratch_).subspan(slot * frames_, frames_)};
            inputViews_.assign(inputIds_.size(), fw::sparse_exec::ConstChannelBlock{});
        }
    }

    // Exact roster match: same count, every id known and unique,
    // every block exactly frames_ frames. Fills inputViews_ in
    // roster order on success.
    bool shapeMatches(std::span<const fw::sparse_exec::ConstChannelBlock> inputs) noexcept {
        if (inputs.size() != inputIds_.size() || inputs.empty()) return false;
        std::array<bool, fw::sparse_exec::kMaxInputs> seen{};
        for (const fw::sparse_exec::ConstChannelBlock& block : inputs) {
            if (block.frames.size() != frames_) return false;
            std::size_t slot = inputIds_.size();
            for (std::size_t i = 0; i < inputIds_.size(); ++i)
                if (inputIds_[i] == block.id) slot = i;
            if (slot == inputIds_.size() || seen[slot]) return false;
            seen[slot] = true;
            inputViews_[slot] = fw::sparse_exec::ConstChannelBlock{block.id, block.frames};
        }
        return true;
    }

    void poisonScratch() noexcept {
        for (Frame& frame : scratch_) frame = kPoisonSentinel;
    }

    fw::sparse_gate::SessionGate gate_; // Sole instance; never exposed.
    std::uint64_t owner_ = 0; // Assigned once; never reused; 0 = exhausted.
    std::uint64_t bindingVersion_ = 0; // Control version of the bound epoch; 0 = unbound.
    bool bound_ = false;
    std::size_t frames_ = 0;
    std::vector<std::uint32_t> inputIds_;
    std::vector<std::uint32_t> outputIds_;
    std::vector<Frame> scratch_; // Flat: outputIds_.size() * frames_, roster order.
    std::vector<fw::sparse_exec::ConstChannelBlock> inputViews_;
    std::vector<fw::sparse_exec::ChannelBlock> outputViews_;
};

} // namespace fw::sparse_publish
