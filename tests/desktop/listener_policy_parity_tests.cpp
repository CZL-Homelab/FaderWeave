// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::listener_policy_parity. No devices,
// permissions, files or audio. Built by the portable native CTest target;
// can also be compiled directly with g++ -std=c++20.
#include "audio/listener_policy_parity.hpp"

#include <iostream>
#include <limits>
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

void conservativeMaskRequiresTrustShapeAndIsolation() {
    using fw::listener_provenance::ListenerConfig;
    const auto configFor = [](unsigned listener, bool probe, bool rehearsal) {
        return ListenerConfig{listener, probe, rehearsal};
    };

    // Every listener x all 32 open masks on a clean, isolated 5x4 probe.
    for (unsigned listener = 1; listener <= 4; ++listener) {
        const auto policy = policyFor(listener);
        check(policy.has_value(), "policy present");
        const unsigned bothAllowed =
            ~policy->interviewMask & ~policy->rdMask & allInputs;
        const auto trustedConfig = configFor(listener, true, true);
        for (unsigned openMask = 0; openMask <= allInputs; ++openMask) {
            const auto result =
                conservativeAllowedMask(probeMatrix(), trustedConfig, openMask);
            check(result.has_value(), "clean trusted probe returns conservative mask");
            check(*result == (openMask & bothAllowed),
                  "conservative mask is openMask intersected with both allowed sets");
            check((*result & ~openMask) == 0, "conservative mask never adds inputs");
            check((*result & policy->interviewMask) == 0,
                  "conservative mask respects actual Interview exclusion");
            check((*result & policy->rdMask) == 0,
                  "conservative mask respects R&D exclusion");
        }

        // When the matrix itself uses every caller-open bit on this listener,
        // actual Interview isolation decides whether a mask is returned at all.
        for (unsigned openMask = 0; openMask <= allInputs; ++openMask) {
            const auto result = conservativeAllowedMask(
                withOpen(listener, openMask), trustedConfig, openMask);
            if ((openMask & policy->interviewMask) == 0) {
                check(result.has_value(), "isolated matrix returns conservative mask");
                check(*result == (openMask & bothAllowed),
                      "isolated matrix mask matches both allowed sets");
            } else {
                check(!result.has_value(),
                      "non-isolated matrix fails closed despite valid mask");
            }
        }
    }

    // L3 self/phone and OBS are excluded by Interview; tablet/player by R&D.
    {
        const auto policy = policyFor(3);
        check(policy.has_value(), "L3 policy present");
        const auto config = configFor(3, true, true);
        for (unsigned openMask = 0; openMask <= allInputs; ++openMask) {
            const auto result = conservativeAllowedMask(probeMatrix(), config, openMask);
            check(result.has_value(), "L3 clean probe returns mask");
            check(*result == (openMask & bit(0)),
                  "L3 only host mic can survive both rules");
            if (openMask & (phone | obs)) {
                check(!conservativeAllowedMask(withOpen(3, openMask), config, openMask),
                      "L3 phone/OBS route fails actual isolation");
            }
        }
        check(!conservativeAllowedMask(withOpen(3, phone), config, allInputs),
              "L3 phone matrix rejected");
        check(!conservativeAllowedMask(withOpen(3, obs), config, allInputs),
              "L3 OBS matrix rejected");
        const auto tabletOnly = conservativeAllowedMask(
            withOpen(3, tablet), config, tablet | obs);
        check(tabletOnly.has_value() && *tabletOnly == 0,
              "L3 R&D-excluded tablet is not in conservative mask");
    }

    // L4 self/tablet and OBS are excluded by Interview; OBS/player by R&D.
    {
        const auto policy = policyFor(4);
        check(policy.has_value(), "L4 policy present");
        const auto config = configFor(4, true, true);
        for (unsigned openMask = 0; openMask <= allInputs; ++openMask) {
            const auto result = conservativeAllowedMask(probeMatrix(), config, openMask);
            check(result.has_value(), "L4 clean probe returns mask");
            check(*result == (openMask & (bit(0) | bit(1))),
                  "L4 only host mic and phone survive both rules");
            if (openMask & (tablet | obs)) {
                check(!conservativeAllowedMask(withOpen(4, openMask), config, openMask),
                      "L4 tablet/OBS route fails actual isolation");
            }
        }
        check(!conservativeAllowedMask(withOpen(4, tablet), config, allInputs),
              "L4 tablet matrix rejected");
        check(!conservativeAllowedMask(withOpen(4, obs), config, allInputs),
              "L4 OBS matrix rejected");
        const auto obsOnly = conservativeAllowedMask(
            withOpen(4, allInputs & ~policy->interviewMask), config, obs | player);
        check(obsOnly.has_value() && *obsOnly == 0,
              "L4 R&D-excluded OBS/player leave empty conservative mask");
    }

    // L2 Interview allows player but R&D excludes it: intersection drops it.
    {
        const auto config = configFor(2, true, true);
        const auto result = conservativeAllowedMask(withOpen(2, player), config, allInputs);
        check(result.has_value(), "L2 player matrix is actually isolated");
        check(*result == (allInputs & ~player), "L2 conservative mask drops R&D player");
    }

    // Trust, listener, mask width and matrix shape all fail closed.
    for (unsigned listener = 1; listener <= 4; ++listener) {
        check(!conservativeAllowedMask(probeMatrix(), configFor(listener, false, true),
                                       allInputs),
              "probe=false rejected");
        check(!conservativeAllowedMask(probeMatrix(), configFor(listener, true, false),
                                       allInputs),
              "rehearsal=false rejected");
        check(!conservativeAllowedMask(probeMatrix(), configFor(listener, false, false),
                                       allInputs),
              "untrusted config rejected");
    }
    for (unsigned listener : {0u, 5u, 99u, ~0u}) {
        const auto config = configFor(listener, true, true);
        check(!conservativeAllowedMask(probeMatrix(), config, allInputs),
              "unknown listener rejected by trusted gate");
    }
    for (unsigned mask : {allInputs + 1u, 0x20u, 0x3fu, 0xffu, ~0u}) {
        check(!conservativeAllowedMask(probeMatrix(), configFor(3, true, true), mask),
              "open mask wider than five inputs rejected");
    }
    struct Shape { unsigned inputs, outputs; };
    const Shape bad[] = {{4, 4}, {5, 3}, {5, 5}, {6, 4}, {0, 0}, {8, 8}};
    for (const auto& shape : bad) {
        Matrix matrix;
        matrix.inputs = shape.inputs;
        matrix.outputs = shape.outputs;
        check(!conservativeAllowedMask(matrix, configFor(3, true, true), allInputs),
              "wrong matrix shape rejected even when trusted and isolated");
    }
    // A forbidden route into the target column fails closed even if another
    // column is appropriately routed.
    Matrix wrong = probeMatrix();
    open(wrong, 1, 2); // phone to L3
    check(!conservativeAllowedMask(wrong, configFor(3, true, true), phone),
          "forbidden route into target column rejected");
    Matrix other = probeMatrix();
    open(other, 1, 0); // phone to L1, not L3
    const auto otherResult = conservativeAllowedMask(other, configFor(3, true, true), allInputs);
    check(otherResult.has_value(), "wrong listener column does not block L3 comparison");
}

void observedSnapshotRequiresActualSendsAndIsolation() {
    using fw::listener_provenance::ListenerConfig;
    const auto configFor = [](unsigned listener, bool probe, bool rehearsal) {
        return ListenerConfig{listener, probe, rehearsal};
    };

    // Explicit single-sided pans count as open observed sends. Closed and
    // unopened target sends and other listener columns stay excluded.
    Matrix panned = probeMatrix();
    panned.sends[0][0] = Frame{0.75f, 0.f};   // host left only -> L1
    panned.sends[1][0] = Frame{0.f, 0.5f};    // phone right only -> L1
    panned.sends[2][0] = Frame{0.f, 0.f};     // hard closed route -> L1
    panned.sends[4][3] = Frame{0.25f, 0.25f}; // independent route -> L4
    const auto l1Observed = observedOpenMask(panned, 1);
    check(l1Observed.has_value() && *l1Observed == (bit(0) | bit(1)),
          "single-sided pans observed; closed send omitted; other columns ignored");
    const auto l1Allowed = observedAllowedMask(panned, configFor(1, true, true));
    check(l1Allowed.has_value() && *l1Allowed == (bit(0) | bit(1)),
          "L1 snapshot excludes closed and unopened sends");
    const auto l3Allowed = observedAllowedMask(panned, configFor(3, true, true));
    check(l3Allowed.has_value() && *l3Allowed == 0,
          "other listener column and unopened sends stay unavailable");
    const auto l4Observed = observedOpenMask(panned, 4);
    check(l4Observed.has_value() && *l4Observed == player,
          "independent L4 route observed in its own column only");
    const auto l4Allowed = observedAllowedMask(panned, configFor(4, true, true));
    check(l4Allowed.has_value() && *l4Allowed == 0,
          "L4 player removed by R&D exclusion");

    // An empty snapshot cannot inherit caller-open permissions, while the
    // existing conservative entry remains unchanged for its original API.
    const auto emptyObserved = observedAllowedMask(probeMatrix(), configFor(1, true, true));
    check(emptyObserved.has_value() && *emptyObserved == 0,
          "empty snapshot yields empty observed mask");
    const auto callerWide =
        conservativeAllowedMask(probeMatrix(), configFor(1, true, true), allInputs);
    check(callerWide.has_value() && *callerWide == allInputs,
          "existing API still trusts caller openMask on clean probe");

    // L3 tablet is Interview-allowed but R&D-excluded; only observed host
    // survives. A hard-zero phone route is closed and does not fail isolation.
    Matrix mixed = probeMatrix();
    mixed.sends[0][2] = Frame{0.f, 0.4f}; // host right only -> L3
    mixed.sends[1][2] = Frame{-0.f, 0.f}; // hard closed phone self route -> L3
    mixed.sends[2][2] = Frame{0.3f, 0.f}; // tablet left only -> L3
    const auto mixedObserved = observedOpenMask(mixed, 3);
    check(mixedObserved.has_value() && *mixedObserved == (bit(0) | bit(2)),
          "L3 observes panned host and tablet, not closed self route");
    const auto mixedAllowed = observedAllowedMask(mixed, configFor(3, true, true));
    check(mixedAllowed.has_value() && *mixedAllowed == bit(0),
          "L3 snapshot keeps only host after both exclusion masks");

    // Accidentally enabled self-feedback fails real Interview isolation.
    Matrix phoneSelf = probeMatrix();
    phoneSelf.sends[0][2] = Frame{0.5f, 0.5f};
    phoneSelf.sends[1][2] = Frame{1.f, 0.f}; // phone -> phone return (L3)
    const auto phoneSelfObserved = observedOpenMask(phoneSelf, 3);
    check(phoneSelfObserved.has_value() &&
              *phoneSelfObserved == (bit(0) | bit(1)),
          "L3 self-feedback is observed in raw snapshot");
    check(!observedAllowedMask(phoneSelf, configFor(3, true, true)),
          "L3 self-feedback fails closed on real isolation");
    Matrix tabletSelf = probeMatrix();
    tabletSelf.sends[2][3] = Frame{0.f, 1.f}; // tablet -> tablet return (L4)
    check(!observedAllowedMask(tabletSelf, configFor(4, true, true)),
          "L4 self-feedback fails closed on real isolation");

    // Non-finite or negative coefficients in the target column fail closed.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const Frame badFrames[] = {
        {nan, 0.f}, {0.f, nan}, {inf, 1.f}, {1.f, -inf},
        {-0.1f, 0.f}, {0.f, -0.1f}, {1.f, -0.5f},
    };
    for (unsigned listener = 1; listener <= 4; ++listener) {
        for (unsigned input = 0; input < 5; ++input) {
            for (const auto& bad : badFrames) {
                Matrix badMatrix = probeMatrix();
                badMatrix.sends[input][listener - 1] = bad;
                check(!observedOpenMask(badMatrix, listener),
                      "bad target coefficient fails observed mask");
                check(!observedAllowedMask(badMatrix, configFor(listener, true, true)),
                      "bad target coefficient fails snapshot allowed mask");
            }
        }
    }

    // Wrong shape, unknown listener and untrusted config fail closed.
    struct Shape { unsigned inputs, outputs; };
    const Shape badShapes[] = {{4, 4}, {5, 3}, {5, 5}, {6, 4}, {0, 0}, {8, 8}};
    for (const auto& shape : badShapes) {
        Matrix matrix;
        matrix.inputs = shape.inputs;
        matrix.outputs = shape.outputs;
        check(!observedOpenMask(matrix, 3), "observed mask rejects wrong shape");
        check(!observedAllowedMask(matrix, configFor(3, true, true)),
              "snapshot allowed mask rejects wrong shape");
    }
    for (unsigned listener : {0u, 5u, 99u, ~0u}) {
        check(!observedOpenMask(probeMatrix(), listener),
              "observed mask rejects unknown listener");
        check(!observedAllowedMask(probeMatrix(), configFor(listener, true, true)),
              "snapshot allowed mask rejects unknown listener");
    }
    for (unsigned listener = 1; listener <= 4; ++listener) {
        check(!observedAllowedMask(probeMatrix(), configFor(listener, false, true)),
              "snapshot probe=false rejected");
        check(!observedAllowedMask(probeMatrix(), configFor(listener, true, false)),
              "snapshot rehearsal=false rejected");
        check(!observedAllowedMask(probeMatrix(), configFor(listener, false, false)),
              "snapshot untrusted config rejected");
    }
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
        conservativeMaskRequiresTrustShapeAndIsolation();
        observedSnapshotRequiresActualSendsAndIsolation();
        rejectsUnknownListenerAndShape();
        std::cout << "listener policy parity: masks, difference, isolation, rejection ok\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
