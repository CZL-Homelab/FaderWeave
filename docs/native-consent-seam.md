# Native consent seam (test-only)

Status: **experimental and test-only.** This matrix describes the
mock foreground-review consent contract used to exercise the
fresh-take gate against real isolated `StudioBridge` probes. It is
not production authorization.

Not wired, and not claimed:

- No real foreground consent UI or user gesture exists. The
  `reviewConsent()` prompt seam exists with a default-deny
  implementation, but no production host overrides it, and
  `requestOwnerConsent()` is private to the `Simulation` test
  seam. `canSwap()` (foreground window) and `canReview()`
  (visible review window) are eligibility only; they never grant
  consent, and a prompt's `approved` outcome is only a report
  until the bridge re-issues.
- No `Rec` / recording entry point consumes this contract. No
  renderer, JS, diagnostic, remote, macro or tray request can begin
  or decide a review, and `StudioBridge` exposes no consent action.
- `FreshTakeGate::capture(..., LocalForeground, true)` remains an
  R&D assertion path that trusts caller-supplied values. It is
  linked into no host target and must not be used for production
  capture. Production-shaped capture goes only through
  `captureFromIssuedOwner()` with an owner-issued token.
- Real user consent remains unverified. Nothing here authorizes a
  take on a real device.

## State matrix

| Seam | Owner | Input it trusts | What it proves | Failure behaviour |
|---|---|---|---|---|
| `OwnerObservation` / `ownerObservationAllowsFreshReview` | `StudioBridge` private state + host `canSwap`/`canReview` | Nothing from a request | Native owner state at one instant (running, foreground, reviewable, confirmed receipt, no transfer/unavailable/hold) | Diagnostic only; passing never authorizes anything and no gate accepts it |
| `issueOwnerObservation()` | `StudioBridge` only (private) | Private state + one fresh `Session::planReceiptSnapshot()` | A move-only token bound to owner id, Session id, nonce, run/revision/binding, native epoch and plan serial | Returns `nullopt` unless every owner condition and receipt match hold at that instant |
| `beginMockConsent(run, revision, binding)` | `StudioBridge` only (private; `Simulation` test seam) | Requested identity, checked against one live issuance | Eligibility snapshot only | Wrong identity, stale receipt or any owner-condition failure opens nothing and supersedes nothing; a successful begin supersedes every earlier handle |
| `decideMockConsent(consent, decision)` | `StudioBridge` only (private; `Simulation` test seam) | Only `MockConsentDecision::approved` plus a second live issuance, and only the latest successful begin | Explicit mock approval while owner, Session, identity, epoch and serial are unchanged from begin | Rejection, cancellation, moved-from or superseded handle, or any plan/binding/epoch/serial/hold/transfer/unavailable/foreground/stop/restart change returns `nullopt`; a superseded decide does not disturb the current review; the handle is consumed by the move either way |
| `requestOwnerConsent(run, revision, binding)` / host `reviewConsent(request)` | `StudioBridge` private path; host override on the owner's UI thread | Host outcome only, after a begin and before a deciding re-issuance | Approved report plus a second live issuance matching the begin record exactly | Prompt never runs on a failed begin; default prompt denies (cancelled); rejection, cancellation, window loss, re-entrant request, or any owner-state change in between returns `nullopt` and consumes the review |
| `FreshTakeGate::captureFromIssuedOwner(identity, token)` | Gate bound to one owner id + one `Session` | Token only; identity re-presented | Token matches a fresh snapshot of the gate's own Session | Moved-from, foreign-owner, foreign-Session, standalone-gate or stale tokens fail closed without touching the registry |
| `FreshTakeGate::armFresh` / `bindFresh` / `beginFresh` | Gate registry + fresh snapshot | Re-presented identity/query and request | Captured approval still matches current epoch/serial | Freshness failure poisons the capture or expires the active approval; gate rejections do not burn the capture |

## Responsibility

- The bridge owns eligibility and the mock decision; it never
  trusts a caller-supplied `foregroundConfirmed` bool on this path.
- The gate owns the approval registry and re-checks every step
  against a fresh read-only snapshot. Snapshots never consume
  `Session::poll()` events.
- Admission is serial by construction: all `StudioBridge` calls
  belong to the owner's UI thread, and `Session::replace` /
  `planReceiptSnapshot` take the Session mutex. A renderer
  swap request is rejected on a probe before any `replace`;
  a queued swap sets the bridge transfer ticket synchronously
  at commit, which blocks issuance and decision until the
  owner's `pollSwap` clears it. No additional admission lock
  exists or is needed; `queuedSwapAndStaleBindingAdmission`
  pins this order with the `Simulation` seams only.
- Tests own all inputs. Synthetic probes use in-memory sinks and
  the `Simulation` seams (`setBinding`, `setTransfer`,
  `setUnavailable`) only to record bridge-private state a probe
  cannot produce (real bindings arrive via `swapCommit`/`pollSwap`);
  issuance still requires real poll confirmation and a fresh
  Session snapshot. No test touches a real device or setting.

## Still unbuilt

1. A real host foreground-consent UI overriding
   `reviewConsent()` that produces an approval through the
   trusted owner path, replacing the mock decision.
2. A reviewed `Rec` entry that consumes a captured fresh approval
   end to end. Until both exist, do not claim production
   authorization from this seam.


## Token and consent lifecycle audit

Audited at `2a276db` (items 1-2 of this batch). No production
code path was changed by the audit; the findings are pinned
here so a future wiring change re-checks them instead of
re-deriving them.

- Move-once, by construction: `OwnerIssuedObservation` and
  `MockConsent` have no public constructor or field, are
  non-copyable, and zero their source on move. A moved-from
  handle reports `issued() == false` and fails closed at both
  `decideMockConsent()` and `captureFromIssuedOwner()`.
  `FreshTakeGate::captureFromIssuedOwner()` takes the token by
  value, so even a failed capture consumes the caller's handle.
- No all-true public struct is accepted anywhere. The gate
  reads only the token's private fields and re-checks them
  against a fresh `Session::planReceiptSnapshot()` of its own
  `Session` object (same `sessionId`, running phase, epoch,
  `accepted == applied == serial`, identity exactly equal to
  the token's). `ownerObservationAllowsFreshReview()` is a
  diagnostic predicate over a public struct; no gate accepts
  its input.
- Nonces are per-bridge and restart at 1, so a nonce match
  alone proves nothing. `decideMockConsent()` additionally
  requires the fresh issuance's owner id, Session id, identity,
  epoch and serial to match the begin record exactly, which
  neutralizes cross-bridge presentation of a handle. Superseded
  and already-decided handles fail closed without clearing the
  live review; a failed begin supersedes nothing.
- Stop is terminal for consent: `stop()` invalidates the plan
  receipt and the re-issuance requires a running phase, so an
  approval decided after stop or restart (new epoch) fails
  closed, and a fresh prompt on the new run must be issued
  separately. `requestOwnerConsent()` additionally refuses a
  re-entrant request while a prompt is pending.
- The R&D `FreshTakeGate::capture(identity, source,
  foregroundConfirmed)` trusts caller-supplied values. It is
  linked into no host target (see `apps/native/CMakeLists.txt`)
  and is a forbidden production wiring path, as is any use of
  `FreshTakeGate::captureFromIssuedOwner()` with a token the
  bound bridge did not issue. Nothing in `Recorder`,
  `Session`'s recording path or the current `record` request
  entry point consumes this seam.

## Production-ready checklist (unbuilt)

Do not claim production authorization until every row is
proved by a test or a reviewed platform change. The state
matrix above describes what exists; this lists only what is
still missing.

| Next step | Where it must live | Proof required | Status |
|---|---|---|---|
| Real foreground consent UI | One `reviewConsent()` override per host: Windows alongside `fw::reviewRecording()` in `apps/windows/audio/record_file.cpp` / `apps/windows/bridge.hpp`; Qt alongside `LinuxBridge::reviewRecording()` in `apps/linux/desktop/studio.cpp`; AppKit alongside `MacBridge::reviewRecording()` in `apps/macos/desktop/studio.mm`. Owner UI thread only; isolated/test mode keeps the default deny (cf. `canSwap()`'s `!test`). | Platform modal test or device-free desktop check (`docs/verification.md#desktop-checks`, `#linux-checks`, `#macos-checks`) showing approved, rejected, cancelled and window-lost outcomes from the real prompt; no renderer, tray, remote or macro entry point reaches it | Unbuilt: no host overrides `reviewConsent()` |
| Native callback result | `OwnerConsentOutcome` only: no confirmation bool, no path, no identity fields. Window loss must be reported as `windowLost`, not as a successful or cancelled-but-valid decision. | `hostConsentCallbackContract` (scripted host) plus the platform check above; grep that no host reads the request as permission | Seam built, default deny; real prompts unbuilt |
| Preflight before capture | `requestOwnerConsent()` (begin, prompt, deciding re-issuance) then `captureFromIssuedOwner()`, then `armFresh` / `bindFresh` / `beginFresh` re-presenting identity at every step. The existing double issuance and gate snapshot checks are the preflight; do not add a single-issuance shortcut. | Extend `hostConsentCallbackContract` to the new host override; keep `queuedSwapAndStaleBindingAdmission` passing | Test-only; no production caller |
| Recording start permission | A reviewed `Rec` entry that runs the preflight above before `Session::startRecording()` and only after `armFresh` succeeds. The current `record` request → `selecting` → `pollRecording()` → `reviewRecording()` path creates a sink without any freshness token. | End-to-end synthetic probe: approved prompt → capture → arm → start on an in-memory sink; rejected/window-lost prompt leaves no sink open and no take started | Unbuilt; production `Recorder` intentionally untouched by this batch |
| Trusted clock | Freshness is epoch/serial based, not wall-clock: `Session::planReceiptSnapshot()` under the Session mutex reports the lifetime-scoped, never-reset `runEpoch` (monotonic per `Session` object) and the accepted/applied serials. No consent TTL exists. | `issuedTokenFailsClosedAfterStop` (epoch change after stop/restart) and the serial-change case of `hostConsentCallbackContract`; any future UI timeout must re-issue rather than substitute for these checks | Proved for epoch/serial; no time-based expiry is claimed or needed |
