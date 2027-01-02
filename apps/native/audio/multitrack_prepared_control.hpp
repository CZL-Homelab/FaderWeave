// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// R&D-only, device-free control-phase sequencing for one prepared
// multitrack take. This is the minimal reusable part extracted from
// the disposable-WAV test seam: it validates shape/roster, arms the
// existing coordinator, activates the existing staging/owner/writer
// in their required order, reports the failing stage, and rolls the
// control objects back on failure. It never creates, opens, renames
// or removes a file, owns no path, and does not decide file
// permissions or sink provenance; the caller owns those and supplies
// already-bound sinks. It is not linked into fw_mix, Session, Recorder
// or any host, and it makes no hard-realtime or real-clock claim.
//
// Handoff to a capture callback is allowed only after every
// allocation and permission-bearing step is complete. The check below
// verifies the allocation-free control state (running coordinator,
// open fresh staging, open owner, bound writer, same generation and
// ticket triple); file creation/permission checks remain with the
// caller. The callback push path itself is not implemented here and
// stays allocation-free in the existing owner/producer.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "multitrack_assembler.hpp"
#include "multitrack_staging.hpp"
#include "multitrack_take.hpp"
#include "multitrack_writer.hpp"
#include "same_clock_block_owner.hpp"
#include "take_authorization.hpp"

namespace fw::multitrack_control {

using multitrack_assembler::ClockDomain;
using multitrack_staging::MultiTrackStaging;
using multitrack_staging::StagingPhase;
using multitrack_take::MultiTrackTakeCoordinator;
using multitrack_take::SinkBinding;
using multitrack_writer::StagingWriterAdapter;
using multitrack_writer::WriterPhase;
using take_authorization::TakeError;
using take_authorization::TakeResult;
using take_authorization::TakeTicket;
using take_authorization::TakeTrack;

enum class PreparedTakeError {
    none = 0,
    invalid_parameters,
    destination_rejected,
    arm_rejected,
    sink_create_failed,
    bind_rejected,
    begin_rejected,
    staging_start_failed,
    owner_bind_failed,
    writer_bind_failed,
};

inline constexpr std::string_view preparedTakeErrorName(PreparedTakeError error) noexcept {
    switch (error) {
        case PreparedTakeError::none: return "none";
        case PreparedTakeError::invalid_parameters: return "invalid_parameters";
        case PreparedTakeError::destination_rejected: return "destination_rejected";
        case PreparedTakeError::arm_rejected: return "arm_rejected";
        case PreparedTakeError::sink_create_failed: return "sink_create_failed";
        case PreparedTakeError::bind_rejected: return "bind_rejected";
        case PreparedTakeError::begin_rejected: return "begin_rejected";
        case PreparedTakeError::staging_start_failed: return "staging_start_failed";
        case PreparedTakeError::owner_bind_failed: return "owner_bind_failed";
        case PreparedTakeError::writer_bind_failed: return "writer_bind_failed";
    }
    return "unknown";
}

struct PreparedControlResult {
    bool ok = false;
    PreparedTakeError error = PreparedTakeError::none;
    std::size_t trackIndex = 0;
    bool rolledBack = false;
};

// Validate only the device-independent geometry and reviewed ordered
// roster. Channel/sample-rate and directory/file guards stay with the
// caller that owns the sink format.
inline PreparedControlResult validatePreparedControl(
    std::uint32_t bytesPerFrame, std::uint32_t framesPerBlock,
    std::size_t capacityBlocks, std::span<const TakeTrack> roster) noexcept {
    using take_authorization::isValidTrackKind;
    if (bytesPerFrame == 0 || bytesPerFrame > kMaxBytesPerFrame)
        return {false, PreparedTakeError::invalid_parameters, 0, false};
    if (framesPerBlock == 0 || framesPerBlock > multitrack_staging::kMaxBlockFrames)
        return {false, PreparedTakeError::invalid_parameters, 0, false};
    if (capacityBlocks == 0 || capacityBlocks > multitrack_staging::kMaxStagingBlocks)
        return {false, PreparedTakeError::invalid_parameters, 0, false};
    if (roster.empty() || roster.size() > take_authorization::kMaxTakeTracks)
        return {false, PreparedTakeError::invalid_parameters, 0, false};
    for (std::size_t i = 0; i < roster.size(); ++i) {
        const TakeTrack& track = roster[i];
        if (!isValidTrackKind(track.kind) || !track.reviewed)
            return {false, PreparedTakeError::invalid_parameters, i, false};
        for (std::size_t j = 0; j < i; ++j)
            if (roster[j].kind == track.kind)
                return {false, PreparedTakeError::invalid_parameters, i, false};
    }
    return {true, PreparedTakeError::none, 0, false};
}

// Arm before any caller-owned file exists, so an authorization or
// destination rejection cannot create or touch a file.
inline PreparedControlResult armPreparedTake(
    MultiTrackTakeCoordinator& take, std::span<const TakeTrack> roster,
    std::string_view destination, std::uint64_t generation) {
    const TakeResult armed = take.arm(take_authorization::ArmRequest{
        take_authorization::TakeSource::LocalForeground, true, roster,
        std::string(destination), generation});
    if (!armed.ok) {
        const bool destinationError =
            armed.error == TakeError::destination_empty ||
            armed.error == TakeError::destination_too_long ||
            armed.error == TakeError::destination_path_like ||
            armed.error == TakeError::destination_reserved ||
            armed.error == TakeError::destination_duplicate;
        return {false, destinationError ? PreparedTakeError::destination_rejected
                                        : PreparedTakeError::arm_rejected,
                0, take.phase() == multitrack_take::CoordinatorPhase::idle};
    }
    return {true, PreparedTakeError::none, 0, false};
}

struct PreparedActivation {
    std::span<const TakeTrack> roster{};
    std::span<const SinkBinding> bindings{};
    std::string_view destination{};
    std::uint64_t generation = 0;
    ClockDomain domain{};
};

namespace prepared_control_detail {

inline PreparedControlResult rollback(
    MultiTrackTakeCoordinator& take, MultiTrackStaging* startedStaging,
    block_owner::SameClockBlockOwner* boundOwner, TakeTicket ticket,
    PreparedTakeError error, std::size_t trackIndex) noexcept {
    // Quiesce only objects this activation actually bound. A caller's
    // pre-existing owner/writer/staging is never touched on an early
    // failure before this activation acquired it.
    bool ownerClosed = true;
    if (boundOwner != nullptr) {
        if (boundOwner->status().phase == block_owner::OwnerPhase::open) {
            // Producer abort quiesce only: the writer handshake is not
            // faked here, but the owner must not remain open on a
            // rolled-back staging/take.
            (void)boundOwner->abort();
        }
        ownerClosed = boundOwner->status().phase != block_owner::OwnerPhase::open;
    }
    bool stagingClosed = true;
    if (startedStaging != nullptr) {
        auto stagingStatus = startedStaging->status();
        if (stagingStatus.phase == StagingPhase::open ||
            stagingStatus.phase == StagingPhase::draining) {
            (void)startedStaging->requestAbort(
                ticket, multitrack_staging::StagingAbortReason::interrupted);
            stagingStatus = startedStaging->status();
        }
        if (stagingStatus.phase == StagingPhase::aborting) {
            startedStaging->producerStop();
            stagingClosed = startedStaging->completeAbort(ticket);
        } else {
            stagingClosed = stagingStatus.phase == StagingPhase::closed ||
                            stagingStatus.phase == StagingPhase::aborted ||
                            stagingStatus.phase == StagingPhase::idle;
        }
    }
    if (!take.stop().ok && take.phase() != multitrack_take::CoordinatorPhase::idle) {
        // A seal failure during cancel keeps the failed core as evidence
        // on the first stop; the documented second stop confirms reset.
        (void)take.stop();
    }
    const bool coordinatorReset =
        take.phase() == multitrack_take::CoordinatorPhase::idle;
    return {false, error, trackIndex,
            ownerClosed && stagingClosed && coordinatorReset};
}

} // namespace prepared_control_detail

// Bind supplied sinks and start the existing controls in their strict
// order. On any failure only the objects this activation actually
// acquired are rolled back: a bound owner is quiesced, started staging
// is aborted, the coordinator is stopped/reset to idle, and an
// untouched pre-existing owner/writer/staging is left alone. A failed
// activation therefore cannot leave an open owner on aborted staging
// or a running coordinator; caller-owned files are rolled back by the
// caller that created them.
inline PreparedControlResult activatePreparedTake(
    MultiTrackTakeCoordinator& take, MultiTrackStaging& staging,
    block_owner::SameClockBlockOwner& owner, StagingWriterAdapter& writer,
    const PreparedActivation& activation) {
    if (activation.roster.empty() || activation.roster.size() != activation.bindings.size() ||
        activation.roster.size() > take_authorization::kMaxTakeTracks ||
        activation.generation == 0)
        return prepared_control_detail::rollback(
            take, nullptr, nullptr, TakeTicket{}, PreparedTakeError::invalid_parameters, 0);
    const auto bind = take.bindSinks(activation.bindings, activation.destination,
                                     activation.generation);
    if (!bind.ok) {
        return prepared_control_detail::rollback(
            take, nullptr, nullptr, TakeTicket{}, PreparedTakeError::bind_rejected, 0);
    }
    const auto [beginResult, ticket] = take.begin(activation.generation);
    if (!beginResult.ok || !ticket.has_value()) {
        return prepared_control_detail::rollback(
            take, nullptr, nullptr, TakeTicket{}, PreparedTakeError::begin_rejected, 0);
    }
    if (!staging.start(activation.generation, *ticket)) {
        return prepared_control_detail::rollback(
            take, nullptr, nullptr, *ticket, PreparedTakeError::staging_start_failed, 0);
    }
    if (!owner.bind(activation.generation, *ticket, activation.domain,
                    activation.roster)) {
        return prepared_control_detail::rollback(
            take, &staging, nullptr, *ticket, PreparedTakeError::owner_bind_failed, 0);
    }
    if (!writer.bind(*ticket)) {
        return prepared_control_detail::rollback(
            take, &staging, &owner, *ticket, PreparedTakeError::writer_bind_failed, 0);
    }
    return {true, PreparedTakeError::none, 0, false};
}

// Allocation-free handoff gate for the callback producer. It confirms
// every control object is already allocated/bound for the same
// generation/ticket/domain and that staging is fresh; it does not
// open files, verify permissions, allocate or claim a real clock.
inline bool callbackHandoffReady(
    const MultiTrackTakeCoordinator& take, const MultiTrackStaging& staging,
    const block_owner::SameClockBlockOwner& owner,
    const StagingWriterAdapter& writer, std::uint64_t generation,
    TakeTicket ticket, ClockDomain domain) noexcept {
    if (generation == 0 || !ticket.valid() || ticket.issuer == 0 ||
        ticket.generation != generation || domain.id == 0 || !domain.trusted)
        return false;
    if (take.phase() != multitrack_take::CoordinatorPhase::running ||
        take.currentTicket() != ticket)
        return false;
    const auto planGeneration = take.currentPlanGeneration();
    if (!planGeneration.has_value() || *planGeneration != generation)
        return false;
    const auto stagingStatus = staging.status();
    if (stagingStatus.phase != StagingPhase::open ||
        stagingStatus.generation != generation ||
        stagingStatus.boundSerial != ticket.serial ||
        stagingStatus.boundIssuer != ticket.issuer ||
        stagingStatus.nextFrame != 0 || stagingStatus.overflowed ||
        stagingStatus.abortRequested || stagingStatus.producerQuiesced)
        return false;
    const auto ownerStatus = owner.status();
    if (ownerStatus.phase != block_owner::OwnerPhase::open ||
        ownerStatus.generation != generation ||
        ownerStatus.clockDomainId != domain.id ||
        ownerStatus.trackCount == 0)
        return false;
    return writer.phase() == WriterPhase::bound && writer.ticket() == ticket;
}

} // namespace fw::multitrack_control
