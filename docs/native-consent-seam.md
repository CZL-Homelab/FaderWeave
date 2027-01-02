# Native consent seam (test-only)

Status: **experimental and test-only.** This matrix describes the
mock foreground-review consent contract used to exercise the
fresh-take gate against real isolated `StudioBridge` probes. It is
not production authorization.

Not wired, and not claimed:

- No real foreground consent UI or user gesture exists. `canSwap()`
  (foreground window) and `canReview()` (visible review window) are
  eligibility only; they never grant consent.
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

1. A real host foreground-consent UI that produces an approval
   through a trusted owner path, replacing the mock decision.
2. A reviewed `Rec` entry that consumes a captured fresh approval
   end to end. Until both exist, do not claim production
   authorization from this seam.
