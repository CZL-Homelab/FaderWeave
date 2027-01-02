// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Source-only Windows candidate for the host-owned foreground
// consent prompt. NOT linked into fw_windows, NOT included by
// apps/windows/bridge.hpp and NOT wired to any Rec entry or
// renderer request: this header exists so the narrow guard and
// result mapping can be reviewed and syntax-checked on Windows
// before any real prompt is considered. No popup is created
// here and no user gesture is fabricated.
//
// Why Windows is the only candidate platform today: it is the
// only host overriding StudioBridge::canSwap() with a strict
// foreground check (visible, non-iconic, GetForegroundWindow)
// and the only reviewRecording() that re-checks foreground
// before its modal. Linux and macOS leave canSwap() false, so
// owner issuance can never pass there until that is reviewed.
//
// Blockers (implementation intentionally stops here):
// - A modal (MessageBoxW / IFileSaveDialog) can be shown only
//   after the entry check; entry + exit foreground checks
//   cannot observe a transient focus loss during the modal.
//   A real prompt therefore needs a reviewed
//   window-activation-observing prompt, not MessageBoxW.
// - Isolated/test builds must keep the default deny, exactly
//   as canSwap() already requires !test.
// The mapping below is the part that is safe to review now:
// the host supplies only the raw prompt signal and the entry
// foreground fact; the exit foreground fact is re-read here
// from the owner window, and the pure fw::mapHostConsent()
// decides. The bridge still re-issues and grants or denies.
#include "audio/host_consent.hpp"
#include <windows.h>

namespace fw::consent_candidate {

// The strict foreground predicate, mirroring Bridge::canSwap()
// without the !test factor: the caller must gate isolated
// builds separately. Never sufficient alone -- it is one
// observation for mapHostConsent(), never a grant.
inline bool windowsOwnerForeground(HWND owner) noexcept {
    return owner != nullptr && IsWindow(owner) && IsWindowVisible(owner) &&
           !IsIconic(owner) && GetForegroundWindow() == owner;
}

// Map a finished host prompt. foregroundAtEntry is the fact
// captured by the host immediately before showing its modal;
// the exit fact is re-read from the owner window here, so a
// host that reports "approved" after its window lost focus
// still maps to windowLost. observed echoes the request the
// bridge issued; the bridge's deciding re-issuance -- not
// this echo -- is what proves run/revision/binding are
// current.
inline OwnerConsentOutcome mapWindowsPromptResult(HWND owner,
                                                  const OwnerConsentRequest& request,
                                                  HostConsentSignal signal,
                                                  bool foregroundAtEntry,
                                                  bool promptAlreadyPending) noexcept {
    HostConsentObservation observation;
    observation.windowAlive = owner != nullptr && IsWindow(owner) != FALSE;
    observation.foregroundAtEntry = foregroundAtEntry;
    observation.foregroundAtExit = windowsOwnerForeground(owner);
    observation.promptAlreadyPending = promptAlreadyPending;
    observation.requested = request;
    observation.observed = request;
    observation.signal = signal;
    return mapHostConsent(observation);
}

// Deliberate deny: no prompt exists yet. A future reviewed
// override may call a real host-owned modal and map its raw
// result through mapWindowsPromptResult(); until the
// activation-observing blocker above is cleared, this must
// stay a deny and must not be wired into Bridge.
inline OwnerConsentOutcome windowsConsentPrompt(HWND /*owner*/,
                                                const OwnerConsentRequest& /*request*/,
                                                bool /*isolated*/) noexcept {
    return OwnerConsentOutcome::cancelled;
}

} // namespace fw::consent_candidate
