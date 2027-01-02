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

} // namespace fw::listener_policy_parity
