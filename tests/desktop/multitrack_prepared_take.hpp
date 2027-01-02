// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Test-only single creation/pre-provision seam for the offline
// multitrack take: validates geometry and the reviewed roster before
// any external file exists, creates the disposable WAV sinks, and
// registers them only after every construction/allocation succeeds.
// A failed preparation publishes no Partial take object and removes
// only the files created by that same attempt (a pre-existing file is
// never overwritten or removed). It opens files only inside the
// caller-supplied temporary directory through DisposableWavSink and is
// never linked into fw_mix, Recorder or any host.
//
// Clock domain, origin frame, generation and roster remain caller
// assertions for the R&D path: this seam proves lifecycle ordering, not
// a hardware clock, real file provenance or take authorization beyond
// the existing coordinator/assembler checks.
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include "audio/multitrack_assembler.hpp"
#include "audio/multitrack_staging.hpp"
#include "audio/multitrack_take.hpp"
#include "audio/multitrack_writer.hpp"
#include "audio/same_clock_block_owner.hpp"
#include "audio/take_authorization.hpp"
#include "disposable_wav_sink.hpp"

namespace fw::test {

enum class PreparedTakeError {
    none = 0,
    invalid_parameters,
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

struct PreparedWavTakeRequest {
    std::filesystem::path directory;
    std::string destination;
    std::span<const take_authorization::TakeTrack> roster{};
    std::uint32_t channels = 1;
    std::uint32_t sampleRate = 48000;
    std::uint32_t bytesPerFrame = 4;
    std::uint32_t framesPerBlock = 4;
    std::uint32_t originFrame = 0;
    std::size_t capacityBlocks = 4;
    std::uint64_t generation = 1;
    multitrack_assembler::ClockDomain domain{};
};

struct PreparedTakeResult;

class PreparedWavTake {
public:
    ~PreparedWavTake() = default;
    PreparedWavTake(const PreparedWavTake&) = delete;
    PreparedWavTake& operator=(const PreparedWavTake&) = delete;
    PreparedWavTake(PreparedWavTake&&) = delete;
    PreparedWavTake& operator=(PreparedWavTake&&) = delete;

    // All validation and allocation that can fail happens here, before
    // the returned object is published. On failure the result has no
    // take, error names the failing stage, trackIndex names the sink
    // slot for a sink/bind failure, and filesCleaned reports whether
    // every file created by this attempt is gone.
    static PreparedTakeResult create(const PreparedWavTakeRequest& request);

    multitrack_take::MultiTrackTakeCoordinator& take() noexcept { return *take_; }
    const multitrack_take::MultiTrackTakeCoordinator& take() const noexcept { return *take_; }
    multitrack_staging::MultiTrackStaging& staging() noexcept { return *staging_; }
    const multitrack_staging::MultiTrackStaging& staging() const noexcept { return *staging_; }
    multitrack_assembler::SameClockStemAssembler& assembler() noexcept { return *assembler_; }
    const multitrack_assembler::SameClockStemAssembler& assembler() const noexcept {
        return *assembler_;
    }
    block_owner::SameClockBlockOwner& owner() noexcept { return *owner_; }
    const block_owner::SameClockBlockOwner& owner() const noexcept { return *owner_; }
    multitrack_writer::StagingWriterAdapter& writer() noexcept { return *writer_; }
    const multitrack_writer::StagingWriterAdapter& writer() const noexcept { return *writer_; }

    take_authorization::TakeTicket ticket() const noexcept { return ticket_; }
    std::uint64_t generation() const noexcept { return generation_; }
    std::uint32_t originFrame() const noexcept { return originFrame_; }
    multitrack_assembler::ClockDomain domain() const noexcept { return domain_; }
    std::span<const take_authorization::TakeTrack> roster() const noexcept {
        return std::span<const take_authorization::TakeTrack>(roster_.data(), rosterCount_);
    }
    std::size_t sinkCount() const noexcept { return sinkCount_; }
    DisposableWavSink* sinkAt(std::size_t index) const noexcept {
        return index < sinkCount_ ? sinks_[index].get() : nullptr;
    }
    DisposableWavSink* sink(take_authorization::TrackKind kind) const noexcept {
        for (std::size_t i = 0; i < sinkCount_; ++i)
            if (kinds_[i] == kind) return sinks_[i].get();
        return nullptr;
    }

private:
    PreparedWavTake() = default;

    // Destruction order is reverse declaration: writer, owner,
    // assembler, staging, coordinator, then the caller-owned WAV sinks
    // (so a running coordinator cancels before its sinks go away).
    std::array<std::unique_ptr<DisposableWavSink>, take_authorization::kMaxTakeTracks> sinks_{};
    std::unique_ptr<multitrack_take::MultiTrackTakeCoordinator> take_;
    std::unique_ptr<multitrack_staging::MultiTrackStaging> staging_;
    std::unique_ptr<multitrack_assembler::SameClockStemAssembler> assembler_;
    std::unique_ptr<block_owner::SameClockBlockOwner> owner_;
    std::unique_ptr<multitrack_writer::StagingWriterAdapter> writer_;
    std::array<take_authorization::TakeTrack, take_authorization::kMaxTakeTracks> roster_{};
    std::array<multitrack_take::SinkBinding, take_authorization::kMaxTakeTracks> bindings_{};
    std::array<take_authorization::TrackKind, take_authorization::kMaxTakeTracks> kinds_{};
    std::size_t rosterCount_ = 0;
    std::size_t sinkCount_ = 0;
    take_authorization::TakeTicket ticket_{};
    std::uint64_t generation_ = 0;
    std::uint32_t originFrame_ = 0;
    multitrack_assembler::ClockDomain domain_{};
};

struct PreparedTakeResult {
    bool ok = false;
    PreparedTakeError error = PreparedTakeError::none;
    std::size_t trackIndex = 0;
    bool filesCleaned = false;
    std::unique_ptr<PreparedWavTake> take;
};

namespace prepared_take_detail {

inline const char* basenameFor(take_authorization::TrackKind kind) noexcept {
    switch (kind) {
        case take_authorization::TrackKind::Programme: return "programme.wav";
        case take_authorization::TrackKind::Host: return "host.wav";
        case take_authorization::TrackKind::Guest: return "guest.wav";
    }
    return nullptr;
}

inline PreparedTakeResult failure(PreparedTakeError error, std::size_t trackIndex = 0) {
    return PreparedTakeResult{false, error, trackIndex, false, nullptr};
}

} // namespace prepared_take_detail

inline PreparedTakeResult PreparedWavTake::create(const PreparedWavTakeRequest& request) {
    using namespace take_authorization;
    using multitrack_take::SinkBinding;
    using multitrack_assembler::SameClockStemAssembler;
    using multitrack_staging::kMaxStagingBlocks;
    using multitrack_take::MultiTrackTakeCoordinator;

    if (request.roster.empty() || request.roster.size() > take_authorization::kMaxTakeTracks)
        return prepared_take_detail::failure(PreparedTakeError::invalid_parameters);
    if (request.channels != 1 && request.channels != 2)
        return prepared_take_detail::failure(PreparedTakeError::invalid_parameters);
    if (request.bytesPerFrame != request.channels * 4 ||
        request.bytesPerFrame == 0 || request.bytesPerFrame > kMaxBytesPerFrame)
        return prepared_take_detail::failure(PreparedTakeError::invalid_parameters);
    if (request.sampleRate == 0 ||
        static_cast<std::uint64_t>(request.sampleRate) * request.bytesPerFrame >
            std::numeric_limits<std::uint32_t>::max())
        return prepared_take_detail::failure(PreparedTakeError::invalid_parameters);
    if (request.framesPerBlock == 0 ||
        request.framesPerBlock > multitrack_staging::kMaxBlockFrames)
        return prepared_take_detail::failure(PreparedTakeError::invalid_parameters);
    if (request.capacityBlocks == 0 || request.capacityBlocks > kMaxStagingBlocks)
        return prepared_take_detail::failure(PreparedTakeError::invalid_parameters);
    for (std::size_t i = 0; i < request.roster.size(); ++i) {
        const TakeTrack& track = request.roster[i];
        if (!isValidTrackKind(track.kind) || !track.reviewed ||
            prepared_take_detail::basenameFor(track.kind) == nullptr)
            return prepared_take_detail::failure(PreparedTakeError::invalid_parameters, i);
        for (std::size_t j = 0; j < i; ++j)
            if (request.roster[j].kind == track.kind)
                return prepared_take_detail::failure(PreparedTakeError::invalid_parameters, i);
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(request.directory, ec) || ec)
        return prepared_take_detail::failure(PreparedTakeError::invalid_parameters);

    auto prepared = std::unique_ptr<PreparedWavTake>(new PreparedWavTake());
    prepared->take_ = std::make_unique<MultiTrackTakeCoordinator>(request.bytesPerFrame);
    prepared->staging_ = std::make_unique<multitrack_staging::MultiTrackStaging>(
        request.capacityBlocks, request.roster.size(), request.bytesPerFrame,
        request.framesPerBlock);
    prepared->rosterCount_ = request.roster.size();
    for (std::size_t i = 0; i < prepared->rosterCount_; ++i)
        prepared->roster_[i] = request.roster[i];
    prepared->assembler_ = std::make_unique<SameClockStemAssembler>(
        *prepared->staging_, *prepared->take_, request.bytesPerFrame, request.framesPerBlock);
    prepared->owner_ = std::make_unique<block_owner::SameClockBlockOwner>(*prepared->assembler_);
    prepared->writer_ = std::make_unique<multitrack_writer::StagingWriterAdapter>(
        *prepared->staging_, *prepared->take_);

    const auto cleanup = [&](PreparedTakeError error, std::size_t trackIndex) {
        std::array<std::filesystem::path, take_authorization::kMaxTakeTracks> created{};
        for (std::size_t i = 0; i < prepared->sinkCount_; ++i)
            if (prepared->sinks_[i]) created[i] = prepared->sinks_[i]->path();
        prepared.reset();
        bool allRemoved = true;
        for (const auto& path : created) {
            if (path.empty()) continue;
            std::error_code removeError;
            std::filesystem::remove(path, removeError);
            std::error_code existsError;
            if (removeError || std::filesystem::exists(path, existsError))
                allRemoved = false;
        }
        PreparedTakeResult result =
            prepared_take_detail::failure(error, trackIndex);
        result.filesCleaned = allRemoved;
        return result;
    };

    const auto arm = prepared->take_->arm(
        ArmRequest{TakeSource::LocalForeground, true,
                   std::span<const TakeTrack>(prepared->roster_.data(), prepared->rosterCount_),
                   request.destination, request.generation});
    if (!arm.ok) return cleanup(PreparedTakeError::arm_rejected, 0);

    for (std::size_t i = 0; i < prepared->rosterCount_; ++i) {
        const TrackKind kind = prepared->roster_[i].kind;
        prepared->sinks_[i] = std::make_unique<DisposableWavSink>(
            request.directory, prepared_take_detail::basenameFor(kind), request.channels,
            request.sampleRate);
        if (!prepared->sinks_[i]->ok()) {
            prepared->sinks_[i].reset();
            return cleanup(PreparedTakeError::sink_create_failed, i);
        }
        prepared->sinks_[i]->setOriginFrame(request.originFrame);
        prepared->kinds_[i] = kind;
        prepared->sinkCount_ = i + 1;
        prepared->bindings_[i] = SinkBinding{kind, prepared->sinks_[i].get()};
    }

    const auto bind = prepared->take_->bindSinks(
        std::span<const SinkBinding>(prepared->bindings_.data(), prepared->rosterCount_),
        request.destination, request.generation);
    if (!bind.ok) return cleanup(PreparedTakeError::bind_rejected, 0);

    const auto [beginResult, ticket] = prepared->take_->begin(request.generation);
    if (!beginResult.ok || !ticket.has_value())
        return cleanup(PreparedTakeError::begin_rejected, 0);
    prepared->ticket_ = *ticket;
    if (!prepared->staging_->start(request.generation, prepared->ticket_))
        return cleanup(PreparedTakeError::staging_start_failed, 0);
    if (!prepared->owner_->bind(request.generation, prepared->ticket_, request.domain,
                                std::span<const TakeTrack>(prepared->roster_.data(),
                                                           prepared->rosterCount_)))
        return cleanup(PreparedTakeError::owner_bind_failed, 0);
    if (!prepared->writer_->bind(prepared->ticket_))
        return cleanup(PreparedTakeError::writer_bind_failed, 0);

    prepared->generation_ = request.generation;
    prepared->originFrame_ = request.originFrame;
    prepared->domain_ = request.domain;
    PreparedTakeResult result;
    result.ok = true;
    result.error = PreparedTakeError::none;
    result.take = std::move(prepared);
    return result;
}

} // namespace fw::test
