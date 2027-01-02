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

} // namespace fw::test
