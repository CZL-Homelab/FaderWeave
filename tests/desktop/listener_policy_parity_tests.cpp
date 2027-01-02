// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::listener_policy_parity. No devices,
// permissions, files or audio: compile directly with g++ -std=c++20.
#include "audio/listener_policy_parity.hpp"

#include <iostream>
#include <stdexcept>

namespace {
using namespace fw::listener_policy_parity;
using fw::Frame;
using fw::Matrix;

constexpr unsigned bit(unsigned input) { return 1u << input; }
constexpr unsigned allInputs = 0x1f;
constexpr unsigned phone = bit(1), tablet = bit(2), obs = bit(3), player = bit(4);

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

Matrix probeMatrix() {
    Matrix matrix;
    matrix.inputs = 5;
    matrix.outputs = 4;
    return matrix;
}

void open(Matrix& matrix, unsigned input, unsigned output) {
    matrix.sends[input][output] = Frame{1.f, 1.f};
}

Matrix withOpen(unsigned listener, unsigned mask) {
    Matrix matrix = probeMatrix();
    for (unsigned input = 0; input < 5; ++input)
        if (mask & bit(input)) open(matrix, input, listener - 1);
    return matrix;
}

void masksAndDifference() {
    struct Expected { unsigned interview, rd, difference; };
    const Expected expected[5] = {
        {0, 0, 0},                                     // unused
        {0, 0, 0},                                     // L1
        {0, player, player},                           // L2
        {phone | obs, tablet | player, (phone | obs) ^ (tablet | player)}, // L3
        {tablet | obs, obs | player, (tablet | obs) ^ (obs | player)},     // L4
    };
    for (unsigned listener = 1; listener <= 4; ++listener) {
        const auto policy = policyFor(listener);
        check(policy.has_value(), "listener 1..4 has a policy");
        check(policy->listener == listener, "policy listener matches");
        check(policy->interviewMask == expected[listener].interview, "Interview mask table");
        check(policy->interviewMask == fw::audition::excludedInputs(listener),
              "Interview mask matches audition::excludedInputs");
        const auto rd = fw::listener_provenance::excludedMaskFor(listener);
        check(rd.has_value() && policy->rdMask == *rd,
              "R&D mask matches listener_provenance::excludedMaskFor");
        check(policy->rdMask == expected[listener].rd, "R&D mask table");
        check(policy->difference == expected[listener].difference, "difference table");
        check(policy->difference == (policy->interviewMask ^ policy->rdMask),
              "difference is the mask XOR");
    }
    check(expected[3].interview == (phone | obs), "L3 Interview excludes phone+OBS");
    check(expected[3].rd == (tablet | player), "L3 R&D excludes tablet+player");
    check(expected[4].interview == (tablet | obs), "L4 Interview excludes tablet+OBS");
    check(expected[4].rd == (obs | player), "L4 R&D excludes OBS+player");
    check(!policyFor(0).has_value() && !policyFor(5).has_value() &&
              !policyFor(99).has_value() && !policyFor(~0u).has_value(),
          "unknown listener has no policy");
}

void actualIsolationUsesInterviewMask() {
    for (unsigned listener = 1; listener <= 4; ++listener) {
        const auto policy = policyFor(listener);
        check(policy.has_value(), "policy present");
        const unsigned real = policy->interviewMask;
        const auto clean = assess(withOpen(listener, allInputs & ~real), listener);
        check(clean.has_value() && clean->isolated, "clearing real mask isolates");
        check(clean->policy.difference == policy->difference, "assessment carries parity");
        for (unsigned input = 0; input < 5; ++input) {
            const auto one = assess(withOpen(listener, bit(input)), listener);
            check(one.has_value(), "shape valid");
            check(one->isolated == ((real & bit(input)) == 0),
                  "per-input isolation follows actual Interview mask");
        }
        check(assess(withOpen(listener, allInputs), listener)->isolated == (real == 0),
              "all sends open follows actual Interview mask");
    }

    // L3: real phone+OBS, R&D tablet+player.
    {
        const auto realAllowed = assess(withOpen(3, tablet | player), 3);
        check(realAllowed.has_value() && realAllowed->isolated,
              "L3 tablet+player allowed by actual Interview");
        const auto rdAllowed = assess(withOpen(3, phone | obs), 3);
        check(rdAllowed.has_value() && !rdAllowed->isolated,
              "L3 phone+OBS rejected despite R&D allowance");
        const auto rdCleared = assess(withOpen(3, allInputs & ~policyFor(3)->rdMask), 3);
        check(rdCleared.has_value() && !rdCleared->isolated,
              "L3 clearing only R&D mask is not actual isolation");
    }

    // L4: real tablet+OBS, R&D OBS+player. R&D cannot authorize tablet or
    // revoke player from the actual Interview rule.
    {
        const auto realPlayer = assess(withOpen(4, player), 4);
        check(realPlayer.has_value() && realPlayer->isolated,
              "L4 player allowed by actual Interview");
        const auto rdTablet = assess(withOpen(4, tablet), 4);
        check(rdTablet.has_value() && !rdTablet->isolated,
              "L4 R&D allowance cannot authorize tablet");
        const auto rdCleared = assess(withOpen(4, allInputs & ~policyFor(4)->rdMask), 4);
        check(rdCleared.has_value() && !rdCleared->isolated,
              "L4 clearing only R&D mask is not actual isolation");
    }

    // L2: R&D excludes player but actual Interview excludes nothing.
    {
        const auto l2Player = assess(withOpen(2, player), 2);
        check(l2Player.has_value() && l2Player->isolated,
              "L2 player allowed by actual Interview");
    }

    // Wrong routing to another listener's column does not affect this
    // listener; the same forbidden route into the target column fails.
    Matrix matrix = probeMatrix();
    open(matrix, 1, 0); // phone to L1
    open(matrix, 2, 3); // tablet to L4
    check(assess(matrix, 3)->isolated, "L3 isolation ignores other listener columns");
    open(matrix, 1, 2); // phone to L3
    check(!assess(matrix, 3)->isolated, "L3 forbidden phone route rejected");
}

void rejectsUnknownListenerAndShape() {
    check(assess(probeMatrix(), 1).has_value(), "valid 5x4 baseline accepted");
    check(!assess(probeMatrix(), 0).has_value(), "listener 0 rejected");
    check(!assess(probeMatrix(), 5).has_value(), "listener 5 rejected");
    check(!assess(probeMatrix(), ~0u).has_value(), "unknown listener rejected");
    struct Shape { unsigned inputs, outputs; };
    const Shape bad[] = {{4, 4}, {5, 3}, {5, 5}, {6, 4}, {0, 0}, {8, 8}};
    for (const auto& shape : bad) {
        Matrix matrix;
        matrix.inputs = shape.inputs;
        matrix.outputs = shape.outputs;
        check(!assess(matrix, 3).has_value(), "non-5x4 matrix rejected even when empty");
    }
}

} // namespace

int main() {
    try {
        masksAndDifference();
        actualIsolationUsesInterviewMask();
        rejectsUnknownListenerAndShape();
        std::cout << "listener policy parity: masks, difference, isolation, rejection ok\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
