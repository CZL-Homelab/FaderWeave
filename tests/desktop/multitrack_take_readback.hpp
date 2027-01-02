// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Test-only joint readback gate: classifies a real multitrack
// CoordinatorStatus snapshot together with the ordered roster and
// readback-validated disposable WAV artifacts. Header-only and
// device-free; it opens no path, file, device or session and never
// patches bytes.
//
// The result distinguishes a complete take from a failed/cancelled
// take that recovered a structurally valid common prefix:
//   * complete requires coordinator phase complete, no error, every
//     seal recovered, gate-accepted == core-accepted == committed,
//     and artifact metadata committed frames equal that prefix.
//   * recovered_common_prefix requires a failed/cancelled coordinator
//     whose core sealed and recovered exactly the committed prefix,
//     even when the artifacts are structurally valid. It is never
//     marked complete.
//   * any roster/readback failure or coordinator/artifact mismatch is
//     rejected; non-terminal phases are incomplete.
//
// This compares test observations only. Neither the status snapshot,
// the opaque artifact identities nor the parsed readback metadata
// prove real file provenance, same-clock capture or take
// authorization; metadata never substitutes for the real gate.
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

#include "audio/multitrack_take.hpp"
#include "audio/take_authorization.hpp"
#include "multitrack_wav_delivery.hpp"

namespace fw::test {

enum class TakeReadbackOutcome {
    rejected = 0,
    incomplete,
    complete,
    recovered_common_prefix,
};

inline constexpr std::string_view takeReadbackOutcomeName(
    TakeReadbackOutcome outcome) noexcept {
    switch (outcome) {
        case TakeReadbackOutcome::rejected: return "rejected";
        case TakeReadbackOutcome::incomplete: return "incomplete";
        case TakeReadbackOutcome::complete: return "complete";
        case TakeReadbackOutcome::recovered_common_prefix: return "recovered_common_prefix";
    }
    return "unknown";
}

enum class TakeReadbackError {
    none = 0,
    artifacts_invalid,
    coordinator_inconsistent,
    artifact_prefix_mismatch,
    failure_not_recovered,
    not_terminal,
    generation_mismatch,
    roster_mismatch,
    owner_mismatch,
};

inline constexpr std::string_view takeReadbackErrorName(
    TakeReadbackError error) noexcept {
    switch (error) {
        case TakeReadbackError::none: return "none";
        case TakeReadbackError::artifacts_invalid: return "artifacts_invalid";
        case TakeReadbackError::coordinator_inconsistent: return "coordinator_inconsistent";
        case TakeReadbackError::artifact_prefix_mismatch: return "artifact_prefix_mismatch";
        case TakeReadbackError::failure_not_recovered: return "failure_not_recovered";
        case TakeReadbackError::not_terminal: return "not_terminal";
        case TakeReadbackError::generation_mismatch: return "generation_mismatch";
        case TakeReadbackError::roster_mismatch: return "roster_mismatch";
        case TakeReadbackError::owner_mismatch: return "owner_mismatch";
    }
    return "unknown";
}

struct TakeReadbackResult {
    TakeReadbackOutcome outcome = TakeReadbackOutcome::rejected;
    TakeReadbackError error = TakeReadbackError::none;
    bool complete = false;
    bool recoveredPrefix = false;
    bool artifactsValid = false;
    bool recovered = false;
    WavDeliveryResult delivery{};
    std::uint64_t acceptedFrames = 0;
    std::uint32_t committedFrames = 0;
};

inline TakeReadbackResult validateTakeReadback(
    const multitrack_take::CoordinatorStatus& status,
    std::span<const take_authorization::TrackKind> expectedRoster,
    std::span<const WavDeliveryArtifact> artifacts) noexcept {
    using multitrack_take::CoordinatorError;
    using multitrack_take::CoordinatorPhase;
    using take_authorization::TakeError;
    TakeReadbackResult result;
    result.acceptedFrames = status.acceptedFrames;
    result.committedFrames = status.committedFrames;
    result.delivery = validateWavDeliveryRoster(expectedRoster, artifacts);
    if (!result.delivery.ok) {
        result.outcome = TakeReadbackOutcome::rejected;
        result.error = TakeReadbackError::artifacts_invalid;
        return result;
    }
    result.artifactsValid = true;
    if (!status.multi.has_value()) {
        result.outcome = TakeReadbackOutcome::rejected;
        result.error = TakeReadbackError::coordinator_inconsistent;
        return result;
    }
    if (status.boundTrackCount != expectedRoster.size()) {
        result.outcome = TakeReadbackOutcome::rejected;
        result.error = TakeReadbackError::roster_mismatch;
        return result;
    }
    for (std::size_t i = 0; i < expectedRoster.size(); ++i) {
        if (status.boundTracks[i].kind != expectedRoster[i]) {
            result.outcome = TakeReadbackOutcome::rejected;
            result.error = TakeReadbackError::roster_mismatch;
            return result;
        }
    }
    const MultiTrackStatus& multi = *status.multi;
    result.recovered = multi.recovered;
    if (status.committedFrames != multi.committed ||
        status.acceptedFrames < static_cast<std::uint64_t>(multi.accepted) ||
        status.acceptedFrames < status.committedFrames ||
        multi.accepted < multi.committed) {
        result.outcome = TakeReadbackOutcome::rejected;
        result.error = TakeReadbackError::coordinator_inconsistent;
        return result;
    }
    if (result.delivery.info.committedFrames != status.committedFrames) {
        result.outcome = TakeReadbackOutcome::rejected;
        result.error = TakeReadbackError::artifact_prefix_mismatch;
        return result;
    }

    if (status.phase == CoordinatorPhase::complete) {
        const bool consistent =
            status.error == CoordinatorError::none &&
            status.authorizationError == TakeError::none &&
            multi.phase == MultiTrackPhase::complete && multi.recovered &&
            multi.accepted == multi.committed &&
            static_cast<std::uint64_t>(multi.accepted) == status.acceptedFrames &&
            status.acceptedFrames == status.committedFrames;
        if (!consistent) {
            result.outcome = TakeReadbackOutcome::rejected;
            result.error = TakeReadbackError::coordinator_inconsistent;
            return result;
        }
        result.outcome = TakeReadbackOutcome::complete;
        result.error = TakeReadbackError::none;
        result.complete = true;
        return result;
    }

    if (status.phase == CoordinatorPhase::failed ||
        status.phase == CoordinatorPhase::cancelled) {
        const bool phaseMatchesCore =
            status.phase == CoordinatorPhase::failed
                ? (multi.phase == MultiTrackPhase::failed ||
                   multi.phase == MultiTrackPhase::cancelled)
                : multi.phase == MultiTrackPhase::cancelled;
        const bool errorMatchesPhase =
            status.phase == CoordinatorPhase::failed
                ? status.error != CoordinatorError::none
                : status.error == CoordinatorError::none;
        if (!phaseMatchesCore || !errorMatchesPhase) {
            result.outcome = TakeReadbackOutcome::rejected;
            result.error = TakeReadbackError::coordinator_inconsistent;
            return result;
        }
        if (!multi.recovered) {
            result.outcome = TakeReadbackOutcome::rejected;
            result.error = TakeReadbackError::failure_not_recovered;
            return result;
        }
        result.outcome = TakeReadbackOutcome::recovered_common_prefix;
        result.error = TakeReadbackError::none;
        result.recoveredPrefix = true;
        result.complete = false;
        return result;
    }

    result.outcome = TakeReadbackOutcome::incomplete;
    result.error = TakeReadbackError::not_terminal;
    return result;
}


// Ordered readback manifest derived from a real coordinator snapshot
// and readback-validated WAV artifacts. It records the traceable
// generation, ordered roster, shared origin interval, common committed
// prefix and an explicit complete/incomplete reason. The manifest is
// only a description of observed local metadata; it never creates or
// invents tracks and is not proof of file provenance, a hardware clock
// or take authorization.
enum class TakeManifestReason {
    none = 0,
    not_terminal,
    recovered_common_prefix,
    failure_not_recovered,
    artifacts_invalid,
    coordinator_inconsistent,
    artifact_prefix_mismatch,
    generation_mismatch,
    roster_mismatch,
    owner_mismatch,
};

inline constexpr std::string_view takeManifestReasonName(
    TakeManifestReason reason) noexcept {
    switch (reason) {
        case TakeManifestReason::none: return "none";
        case TakeManifestReason::not_terminal: return "not_terminal";
        case TakeManifestReason::recovered_common_prefix: return "recovered_common_prefix";
        case TakeManifestReason::failure_not_recovered: return "failure_not_recovered";
        case TakeManifestReason::artifacts_invalid: return "artifacts_invalid";
        case TakeManifestReason::coordinator_inconsistent: return "coordinator_inconsistent";
        case TakeManifestReason::artifact_prefix_mismatch: return "artifact_prefix_mismatch";
        case TakeManifestReason::generation_mismatch: return "generation_mismatch";
        case TakeManifestReason::roster_mismatch: return "roster_mismatch";
        case TakeManifestReason::owner_mismatch: return "owner_mismatch";
    }
    return "unknown";
}

struct TakeReadbackManifest {
    bool valid = false;   // Artifacts and coordinator observations were consistent.
    bool complete = false;
    TakeReadbackOutcome outcome = TakeReadbackOutcome::rejected;
    TakeManifestReason reason = TakeManifestReason::not_terminal;
    TakeReadbackError error = TakeReadbackError::none;
    std::uint64_t generation = 0;
    std::uint64_t issuer = 0;
    std::array<take_authorization::TrackKind, take_authorization::kMaxTakeTracks> roster{};
    std::size_t trackCount = 0;
    std::uint32_t originFrame = 0;
    std::uint32_t sampleRate = 0;
    std::uint32_t bytesPerFrame = 0;
    std::uint32_t committedFrames = 0;
    std::uint64_t acceptedFrames = 0;
    std::uint64_t metadataRangeStart = 0;
    std::uint64_t metadataRangeEnd = 0;
};

inline TakeManifestReason manifestReasonFromError(TakeReadbackError error) noexcept {
    switch (error) {
        case TakeReadbackError::none: return TakeManifestReason::none;
        case TakeReadbackError::artifacts_invalid: return TakeManifestReason::artifacts_invalid;
        case TakeReadbackError::coordinator_inconsistent:
            return TakeManifestReason::coordinator_inconsistent;
        case TakeReadbackError::artifact_prefix_mismatch:
            return TakeManifestReason::artifact_prefix_mismatch;
        case TakeReadbackError::failure_not_recovered:
            return TakeManifestReason::failure_not_recovered;
        case TakeReadbackError::not_terminal: return TakeManifestReason::not_terminal;
        case TakeReadbackError::generation_mismatch:
            return TakeManifestReason::generation_mismatch;
        case TakeReadbackError::roster_mismatch: return TakeManifestReason::roster_mismatch;
        case TakeReadbackError::owner_mismatch: return TakeManifestReason::owner_mismatch;
    }
    return TakeManifestReason::coordinator_inconsistent;
}

namespace take_readback_detail {

inline TakeReadbackManifest buildManifest(
    const multitrack_take::CoordinatorStatus& status,
    std::uint64_t expectedGeneration,
    const take_authorization::TakeOwnerIdentity* expectedOwner,
    std::span<const take_authorization::TrackKind> expectedRoster,
    std::span<const WavDeliveryArtifact> artifacts) noexcept {
    TakeReadbackManifest manifest;
    manifest.generation = status.generation;
    manifest.issuer = status.issuer;
    manifest.trackCount = expectedRoster.size() <= manifest.roster.size()
                              ? expectedRoster.size()
                              : manifest.roster.size();
    for (std::size_t i = 0; i < manifest.trackCount; ++i)
        manifest.roster[i] = expectedRoster[i];
    const auto reject = [&](TakeReadbackError error) {
        manifest.valid = false;
        manifest.complete = false;
        manifest.outcome = TakeReadbackOutcome::rejected;
        manifest.error = error;
        manifest.reason = manifestReasonFromError(error);
        return manifest;
    };
    if (expectedGeneration == 0 || status.generation != expectedGeneration)
        return reject(TakeReadbackError::generation_mismatch);
    if (expectedOwner != nullptr) {
        if (!expectedOwner->valid() || status.issuer != expectedOwner->issuer ||
            status.generation != expectedOwner->generation)
            return reject(TakeReadbackError::owner_mismatch);
        for (const WavDeliveryArtifact& artifact : artifacts) {
            if (!(artifact.owner == *expectedOwner))
                return reject(TakeReadbackError::owner_mismatch);
        }
    }
    const TakeReadbackResult result =
        validateTakeReadback(status, expectedRoster, artifacts);
    manifest.outcome = result.outcome;
    manifest.error = result.error;
    manifest.complete = result.complete;
    manifest.acceptedFrames = result.acceptedFrames;
    manifest.committedFrames = result.committedFrames;
    if (result.artifactsValid) {
        manifest.originFrame = result.delivery.info.originFrame;
        manifest.sampleRate = result.delivery.info.sampleRate;
        manifest.bytesPerFrame = result.delivery.info.bytesPerFrame;
        manifest.metadataRangeStart = result.delivery.info.metadataRangeStart;
        manifest.metadataRangeEnd = result.delivery.info.metadataRangeEnd;
    }
    if (result.outcome == TakeReadbackOutcome::rejected) {
        manifest.valid = false;
        manifest.reason = manifestReasonFromError(result.error);
    } else if (result.outcome == TakeReadbackOutcome::complete) {
        manifest.valid = true;
        manifest.reason = TakeManifestReason::none;
    } else if (result.outcome == TakeReadbackOutcome::recovered_common_prefix) {
        manifest.valid = true;
        manifest.reason = TakeManifestReason::recovered_common_prefix;
    } else {
        manifest.valid = true;
        manifest.reason = TakeManifestReason::not_terminal;
    }
    return manifest;
}

} // namespace take_readback_detail

inline TakeReadbackManifest buildTakeReadbackManifest(
    const multitrack_take::CoordinatorStatus& status,
    std::uint64_t expectedGeneration,
    std::span<const take_authorization::TrackKind> expectedRoster,
    std::span<const WavDeliveryArtifact> artifacts) noexcept {
    return take_readback_detail::buildManifest(
        status, expectedGeneration, nullptr, expectedRoster, artifacts);
}

// Generation/owner-bound form: the expected owner must match the real
// coordinator owner, and every artifact must declare the same owner
// (issuer + generation), so an old take's same-layout files cannot be
// recombined into a newer take's manifest.
inline TakeReadbackManifest buildTakeReadbackManifest(
    const multitrack_take::CoordinatorStatus& status,
    const take_authorization::TakeOwnerIdentity& expectedOwner,
    std::span<const take_authorization::TrackKind> expectedRoster,
    std::span<const WavDeliveryArtifact> artifacts) noexcept {
    return take_readback_detail::buildManifest(
        status, expectedOwner.generation, &expectedOwner, expectedRoster, artifacts);
}
} // namespace fw::test
