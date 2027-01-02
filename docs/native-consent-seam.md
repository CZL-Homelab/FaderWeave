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
| Real foreground consent UI | One `reviewConsent()` override per host: Windows alongside `fw::reviewRecording()` in `apps/windows/audio/record_file.cpp` / `apps/windows/bridge.hpp`; Qt alongside `LinuxBridge::reviewRecording()` in `apps/linux/desktop/studio.cpp`; AppKit alongside `MacBridge::reviewRecording()` in `apps/macos/desktop/studio.mm`. Owner UI thread only; isolated/test mode keeps the default deny (cf. `canSwap()`'s `!test`). | Platform modal test or device-free desktop check (`docs/verification.md#desktop-checks`, `#linux-checks`, `#macos-checks`) showing approved, rejected, cancelled and window-lost outcomes from the real prompt; no renderer, tray, remote or macro entry point reaches it | Partial: Windows source-only guard/mapping candidate (`apps/windows/audio/host_consent_candidate.hpp`, unlinked, prompt still denies); no host overrides `reviewConsent()` yet |
| Native callback result | `OwnerConsentOutcome` only: no confirmation bool, no path, no identity fields. Window loss must be reported as `windowLost`, not as a successful or cancelled-but-valid decision. | `hostConsentCallbackContract` (scripted host) plus the platform check above; grep that no host reads the request as permission | Pure mapping built and unit-tested (`fw::mapHostConsent`, `host-consent` CTest); real prompts unbuilt |
| Preflight before capture | `requestOwnerConsent()` (begin, prompt, deciding re-issuance) then `captureFromIssuedOwner()`, then `armFresh` / `bindFresh` / `beginFresh` re-presenting identity at every step. The existing double issuance and gate snapshot checks are the preflight; do not add a single-issuance shortcut. | Extend `hostConsentCallbackContract` to the new host override; keep `queuedSwapAndStaleBindingAdmission` passing | Test-only; no production caller |
| Recording start permission | A reviewed `Rec` entry that runs the preflight above before `Session::startRecording()` and only after `armFresh` succeeds. The current `record` request → `selecting` → `pollRecording()` → `reviewRecording()` path creates a sink without any freshness token. | End-to-end synthetic probe: approved prompt → capture → arm → start on an in-memory sink; rejected/window-lost prompt leaves no sink open and no take started | Unbuilt; production `Recorder` intentionally untouched by this batch |
| Trusted clock | Freshness is epoch/serial based, not wall-clock: `Session::planReceiptSnapshot()` under the Session mutex reports the lifetime-scoped, never-reset `runEpoch` (monotonic per `Session` object) and the accepted/applied serials. No consent TTL exists. | `issuedTokenFailsClosedAfterStop` (epoch change after stop/restart) and the serial-change case of `hostConsentCallbackContract`; any future UI timeout must re-issue rather than substitute for these checks | Proved for epoch/serial; no time-based expiry is claimed or needed |


## Host candidate audit and C prepared-take contract (2027-01-03)

Source review only. Nothing in this section was run against a
real window, dialog, device or user profile: this environment
has no Qt, MSVC/MinGW or Xcode toolchain, so no platform host
was compiled. The portable `host-consent` test was run; see
the commit record for what was actually executed.

### Which host entry is most trustworthy, and why only Windows

| Host | Existing review entry | Foreground proof | Consent candidate |
|---|---|---|---|
| Windows | `fw::reviewRecording()` in `apps/windows/audio/record_file.cpp` (re-checks `IsWindowVisible && !IsIconic && GetForegroundWindow()==owner` before `IFileSaveDialog::Show(owner)`) | `Bridge::canSwap()` is the only strict override: `!test && visible && !iconic && foreground` | Source-only `apps/windows/audio/host_consent_candidate.hpp`: exit foreground re-read + pure mapping. Prompt itself still denies (blocker below). Not included by `Bridge`, not in `fw_windows`. |
| Linux Qt | `LinuxBridge::reviewRecording()` in `apps/linux/desktop/studio.cpp` (`canReview()` requires visible, non-minimized, active, no dialog) | No `canSwap()` override, so `canSwap()` is always `false` and owner issuance can never pass | Blocked: no `canSwap()` override to review, `QMessageBox::exec()` nested-loop activation loss unproven, and Qt is not installed here to compile even a probe. No implementation added. |
| macOS AppKit | `MacBridge::reviewRecording()` in `apps/macos/desktop/studio.mm` (`canReview()` requires visible, non-miniaturized, `keyWindow`, no sheet) | No `canSwap()` override (always `false`); `FWEvents` reports miniaturize/occlusion/close but not key-window loss | Blocked: no `canSwap()` override, no key-window-loss hook, `NSSavePanel`/`NSAlert` transient loss unproven, no Xcode here. No implementation added. |

`reviewRecording()` chooses a destination file. It is not
multi-track authorization and its sink must never be treated
as consent evidence. A consent prompt, when one exists, must
be a separate host-owned modal whose only output is an
`OwnerConsentOutcome`; the bridge then re-issues.

Remaining Windows blocker: a modal shown after the entry
check cannot observe a transient focus loss *during* the
modal, so entry + exit foreground checks alone do not prove
continuous foreground. Wiring a real prompt needs a reviewed
activation-observing prompt (or an equivalent proof), not a
`MessageBoxW`. Until then the candidate's prompt entry
deliberately returns `cancelled`.

### C prepared-take contract: how a portable adapter connects, without replacing single-track Rec

The C-shaped prepared take is `FreshTakeGate`
(`apps/native/audio/take_plan_freshness.hpp`, header-only,
test-only): `captureFromIssuedOwner(identity, token)` binds
one owner-issued token to one gate-owned `Session` snapshot;
`armFresh(capture, current, ArmRequest)` forwards only after
a fresh snapshot still matches epoch and accepted/applied
serials; `bindFresh(bindings, ...)` and `beginFresh(generation,
current)` re-present the current identity at every step and
expire the approval on any change. A gate rejection does not
burn a capture. The current single-track path is untouched
and must stay so: renderer `record` -> `pollRecording()`
(`selecting`) -> `reviewRecording()` file dialog ->
`Session::startRecording()` on a single post-limiter bus.
That path has no freshness token and is not multi-track
authorization.

A future portable host adapter therefore connects *beside*
that path, never by replacing it:

1. A reviewed host `reviewConsent()` override runs on the
   owner UI thread and returns only an outcome (above).
2. The bridge's private `requestOwnerConsent()` begins,
   prompts under the pending guard, and decides through a
   second live issuance. No renderer, diagnostic, remote,
   macro, tray or pad request reaches this step.
3. The caller captures through `captureFromIssuedOwner()`,
   then `armFresh` -> `bindFresh` (one reviewed
   `SinkBinding` per track) -> `beginFresh`, re-presenting
   identity each time, before any multi-track sink is bound
   or started. Single-track `startRecording()` stays on the
   existing `reviewRecording()` path until a separate,
   reviewed decision changes it.

Production default is off: `StudioBridge::reviewConsent()`
defaults to `cancelled`, no host overrides it, no request
entry exists, and isolated/test builds keep the default deny.
Real-device and real-user-consent proof are independent
gates after the synthetic preflight above; no synthetic
probe in this batch claims either.

### Real-host test plan (not run)

1. Windows, isolated desktop, device-free build: exercise
   the candidate guard/mapping by unit test on MSVC first
   (compile `host_consent_candidate.hpp` into a throwaway
   target, not `fw_windows`), then -- only after the
   activation-observing prompt is reviewed -- a manual modal
   check recording approved, rejected, cancelled and
   window-lost outcomes from the real prompt, with no
   renderer entry able to reach it.
2. Linux/macOS: add and review a strict `canSwap()` override
   first (foreground + visibility + isolated deny), then a
   prompt that reports window loss on activation loss, then
   the same four-outcome check under `#linux-checks` /
   `#macos-checks`. Qt and Xcode builds are required; the
   portable `host-consent` CTest does not substitute for
   them.
3. End to end, synthetic only: approved prompt -> capture ->
   `armFresh` -> `bindFresh` -> `beginFresh` on in-memory
   sinks; rejected / window-lost leaves no sink bound and no
   take started. Real devices and a real user gesture remain
   manual, opt-in checks outside CI.
