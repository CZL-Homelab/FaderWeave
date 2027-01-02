// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Read-only parity comparison between the actual Interview exclusion rule
// and the R&D provenance model. The R&D mask never authorizes routing:
// actual matrix isolation always comes from audition::isolated().
#include "interview.hpp"
#include "listener_provenance.hpp"
#include <optional>

namespace fw::listener_policy_parity {

struct Policy {
    unsigned listener = 0;
    unsigned interviewMask = 0; // audition::excludedInputs()
    unsigned rdMask = 0;        // listener_provenance::excludedMaskFor()
    unsigned difference = 0;    // XOR: input bits where the two masks disagree.
};

inline std::optional<Policy> policyFor(unsigned listener) noexcept {
    if (!fw::listener_provenance::isValidListener(listener)) return std::nullopt;
    const auto rd = fw::listener_provenance::excludedMaskFor(listener);
    if (!rd) return std::nullopt;
    const unsigned interview = fw::audition::excludedInputs(listener);
    return Policy{listener, interview, *rd, interview ^ *rd};
}

struct Assessment {
    Policy policy{};
    bool isolated = false; // audition::isolated() under the actual Interview rule.
};

// Fail closed on unknown listeners and on anything other than the fixed
// five-input, four-output Interview matrix.
inline std::optional<Assessment> assess(const fw::Matrix& matrix, unsigned listener) noexcept {
    const auto policy = policyFor(listener);
    if (!policy || matrix.inputs != 5 || matrix.outputs != 4) return std::nullopt;
    return Assessment{*policy, fw::audition::isolated(matrix, listener)};
}

// Comparison-only safe guard for trusted probe/rehearsal checks. This is
// never production authorization and never authorizes a route or changes
// the R&D policy. It returns a conservative mask only for an explicitly
// trusted listener configuration on the fixed 5x4 matrix with actual
// Interview isolation holding: the caller's openMask intersected with
// both allowed sets (Interview and R&D), so neither rule can widen access.
inline std::optional<unsigned> conservativeAllowedMask(
    const fw::Matrix& matrix,
    const fw::listener_provenance::ListenerConfig& config,
    unsigned openMask) noexcept {
    if (!fw::listener_provenance::isTrusted(config)) return std::nullopt;
    if (openMask > fw::listener_provenance::kInputMask) return std::nullopt;
    const auto assessment = assess(matrix, config.listener);
    if (!assessment || !assessment->isolated) return std::nullopt;
    const unsigned allowed =
        ~assessment->policy.interviewMask & ~assessment->policy.rdMask;
    return openMask & allowed & fw::listener_provenance::kInputMask;
}

} // namespace fw::listener_policy_parity
