// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/host_consent.hpp"
#include <iostream>

namespace {
using namespace fw;

HostConsentObservation good() {
    HostConsentObservation observation;
    observation.windowAlive = true;
    observation.foregroundAtEntry = true;
    observation.foregroundAtExit = true;
    observation.requested = {1, 2, 3};
    observation.observed = {1, 2, 3};
    observation.signal = HostConsentSignal::approved;
    return observation;
}

bool check(bool ok, const char* name) {
    if (!ok) std::cerr << "FAIL: " << name << '\n';
    return ok;
}
} // namespace

int main() {
    bool ok = true;
    // Explicit approval only, with owner at both ends and identity echoed.
    ok &= check(hostConsentOwnerAtPrompt(good()) &&
                mapHostConsent(good()) == OwnerConsentOutcome::approved, "approved");
    // Rejection and cancellation are distinct reports, both denying.
    { auto o = good(); o.signal = HostConsentSignal::rejected;
      ok &= check(mapHostConsent(o) == OwnerConsentOutcome::rejected, "rejected"); }
    { auto o = good(); o.signal = HostConsentSignal::cancelled;
      ok &= check(mapHostConsent(o) == OwnerConsentOutcome::cancelled, "cancelled"); }
    { auto o = good(); o.signal = HostConsentSignal::dismissed;
      ok &= check(mapHostConsent(o) == OwnerConsentOutcome::cancelled, "dismissed"); }
    // Unknown and out-of-range enum values deny by default.
    { auto o = good(); o.signal = HostConsentSignal::unknown;
      ok &= check(mapHostConsent(o) == OwnerConsentOutcome::cancelled, "unknown"); }
    { auto o = good(); o.signal = static_cast<HostConsentSignal>(99);
      ok &= check(mapHostConsent(o) == OwnerConsentOutcome::cancelled, "out-of-range"); }
    { auto o = good(); o.signal = static_cast<HostConsentSignal>(-1);
      ok &= check(mapHostConsent(o) == OwnerConsentOutcome::cancelled, "negative enum"); }
    // Default-constructed observation is a dead window, not a decision.
    ok &= check(!hostConsentOwnerAtPrompt(HostConsentObservation{}) &&
                mapHostConsent(HostConsentObservation{}) == OwnerConsentOutcome::windowLost,
                "default deny");
    // Inactive window at either end reports window loss, even for approval.
    { auto o = good(); o.windowAlive = false;
      ok &= check(!hostConsentOwnerAtPrompt(o) &&
                  mapHostConsent(o) == OwnerConsentOutcome::windowLost, "dead window"); }
    { auto o = good(); o.foregroundAtEntry = false;
      ok &= check(mapHostConsent(o) == OwnerConsentOutcome::windowLost, "not foreground at entry"); }
    { auto o = good(); o.foregroundAtExit = false;
      ok &= check(mapHostConsent(o) == OwnerConsentOutcome::windowLost, "lost foreground at exit"); }
    // Identity must be echoed unchanged: run, revision and binding.
    { auto o = good(); o.observed.revision = 9;
      ok &= check(!hostConsentOwnerAtPrompt(o) &&
                  mapHostConsent(o) == OwnerConsentOutcome::cancelled, "revision echo"); }
    { auto o = good(); o.observed.run = 2;
      ok &= check(mapHostConsent(o) == OwnerConsentOutcome::cancelled, "run echo"); }
    { auto o = good(); o.observed.binding = 4;
      ok &= check(mapHostConsent(o) == OwnerConsentOutcome::cancelled, "binding echo"); }
    // A re-entrant prompt while one is pending denies.
    { auto o = good(); o.promptAlreadyPending = true;
      ok &= check(!hostConsentOwnerAtPrompt(o) &&
                  mapHostConsent(o) == OwnerConsentOutcome::cancelled, "pending reentrant"); }
    // No stickiness: an approved result does not carry into a
    // later loss, unknown or rejection observation.
    {
        auto first = good();
        ok &= check(mapHostConsent(first) == OwnerConsentOutcome::approved, "first approved");
        auto second = good(); second.foregroundAtExit = false;
        ok &= check(mapHostConsent(second) == OwnerConsentOutcome::windowLost, "later loss");
        auto third = good(); third.signal = HostConsentSignal::unknown;
        ok &= check(mapHostConsent(third) == OwnerConsentOutcome::cancelled, "later unknown");
    }
    return ok ? 0 : 1;
}
