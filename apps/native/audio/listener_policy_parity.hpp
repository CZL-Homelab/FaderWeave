// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Read-only parity comparison between the actual Interview exclusion rule
// and the R&D provenance model. The R&D mask never authorizes routing:
// actual matrix isolation always comes from audition::isolated().
#include "interview.hpp"
#include "listener_provenance.hpp"
#include <cmath>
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

// Read-only observation of one listener's actual matrix column. A send is
// open only when both coefficients are finite and non-negative and at least
// one side is strictly positive; both-sided zero is hard closed. Invalid
// shape/listener, non-finite values and negative values fail closed. Other
// listener columns and unopened sends never enter the mask.
inline std::optional<unsigned> observedOpenMask(
    const fw::Matrix& matrix, unsigned listener) noexcept {
    if (matrix.inputs != 5 || matrix.outputs != 4 ||
        !fw::listener_provenance::isValidListener(listener)) return std::nullopt;
    unsigned observed = 0;
    for (unsigned input = 0; input < fw::listener_provenance::kInputCount; ++input) {
        const auto send = matrix.sends[input][listener - 1];
        if (!std::isfinite(send.l) || !std::isfinite(send.r) ||
            send.l < 0.f || send.r < 0.f) return std::nullopt;
        if (send.l > 0.f || send.r > 0.f) observed |= 1u << input;
    }
    return observed;
}

// Separate snapshot-backed comparison entry point. It derives the observed
// mask from the actual listener column instead of trusting a caller mask,
// then combines it with the existing conservative mask (trusted config,
// fixed shape, real Interview isolation and both exclusion sets). Only
// observed sends can survive, so unopened sends never become usable. This
// remains read-only comparison evidence, never production audio authorization.
inline std::optional<unsigned> observedAllowedMask(
    const fw::Matrix& matrix,
    const fw::listener_provenance::ListenerConfig& config) noexcept {
    if (!fw::listener_provenance::isTrusted(config)) return std::nullopt;
    const auto observed = observedOpenMask(matrix, config.listener);
    if (!observed) return std::nullopt;
    return conservativeAllowedMask(matrix, config, *observed);
}

} // namespace fw::listener_policy_parity
