# Studio control API v1

[Phone setup](remote.md) · [中文配对](remote.zh-CN.md) · [OpenAPI 3.1](control-api.openapi.json)

The phone web app and a future Android client can share this contract. Studio is the single authority for one active mix or synthetic rehearsal. The companion has no API for capture, routing, scenes, keyboard input, macros, recording, Hydra, file access or engine transport.

## Client lifecycle

1. Read the selected HTTPS origin and the 32-character invitation from the QR fragment. Strip the fragment immediately. Permit a manually entered origin and invitation. Check the server certificate and hostname, refuse redirects and never retry over HTTP. Loopback HTTP is exclusively for rehearsal on the PC. Never put a token in a query, cookie, log, analytics event or persistent storage.
2. Send UTF-8 JSON with `Content-Type: application/json` and fixed Content-Length up to 1,024 bytes. Omit cookies. A browser must be same-origin. The phone page uses built-in fetch. Native clients can omit Origin. The companion enforces Host and Origin when supplied, plus address and request limits.
3. Start one events stream immediately after pairing. Display the six-digit string including leading zeros. Ask the user to compare both screens and approve on the PC. A device name is display text only. No channel data is sent until approval.
4. Replace the whole view on each `view`. Treat rows as read-only unless `writable` is true. Use the exact run, revision and row ID. Send a single desired edit at a time. A successful edit needs both a 200 response matching the sequence and a newer view. They can arrive in either order. Render only server values.
5. End access with `leave` and clear all state. Clear the panel and stop editing on stream loss, malformed input, run changes, authorization failure, expiry or silence longer than eight seconds. Clear just the meters if meter frames lapse. The web client requires fresh pairing after a disconnect. Never replay queued gestures on resume.

| Request | Body or result |
| --- | --- |
| `POST /api/v1/pair` | Send `invite` and a nonblank `name` up to 32 UTF-16 units. A 201 response contains a pending `token` and comparison `code`. Only this endpoint is anonymous. |
| `GET /api/v1/events` | Use `Authorization: Bearer <token>` here and on the two endpoints below. One UTF-8 JSON object per line, served as `application/x-ndjson`. A new stream replaces the previous stream. |
| `POST /api/v1/control` | Send `seq`, `run`, `revision`, `id`, `field` and `value` only. Returns `seq` and `ok` after Studio acknowledges the request. |
| `POST /api/v1/leave` | Send `{}` to revoke this device. Returns `{"ok":true}`. |

### Android implementation notes

Generate the request and response models from the [schema](control-api.openapi.json). Treat `streamEvents` as a streaming call. Read newline-delimited UTF-8 incrementally across arbitrary byte boundaries. Use a bounded buffer (64 KiB per line is sufficient). Parse each object as the schema named by `x-ndjson-item-schema`. Perform I/O off the UI thread, coalesce meter updates, and cancel the active call on leave. Retain the token only in memory for the current session. Native pairing needs a camera or manual entry, with no microphone permission for control.

| Event | Interpretation |
| --- | --- |
| `pending` | Await desktop approval for up to 60 seconds. |
| `view` | Complete assigned rows in display order. `probe` means synthetic rehearsal. `mix` identifies the independent engine. The rows include local aliases, roles, gains, mute, open and configured path counts. They exclude device keys, process details and raw audio. |
| `meters` | Revision and peaks in view order, in dB. Discard mismatched revisions. Null means unavailable. Input meters are pre-mute. |
| `ping` | Liveness check every three seconds. A missing upstream feed while sharing ends access after about seven seconds. |
| `closed` | Discard the token, meters, view, pending edits and favorites. EOF can also mean revocation. |

### A synthetic edit

For a writable second input at −6 dB, make one step down. The revision is global, so a change to another strip can invalidate this request.

```json
{"seq":1,"run":54,"revision":3,"id":"in2","field":"gain","value":-7}
```

For mute, send `"field":"mute","value":true`. Never send a toggle. A gain step must be exactly ±1 dB from the current value, clamped to [−60, +12]. A no-op is invalid. Increment the positive sequence for every attempt. Only one request per device may be in flight. Acknowledgement confirms a local control change. Verify delivery at the speaker separately.

For an absolute target, send `"field":"gain-set"` with the finished dB value instead of a step:

```json
{"seq":2,"run":54,"revision":3,"id":"in2","field":"gain-set","value":-12}
```

The absolute value must be a finite number within [−60, +12]; a value equal to the current gain is invalid, as is any value outside the range. This is the same channel gain control as the step: it adds no routing, recording or capture capability and keeps the same sequence, run, revision, single-in-flight and edit-lock rules. Each submission is one request.

- 400 means malformed input, an invalid step or an invalid absolute gain. 415 means wrong framing, content type or size.
- 401 or 403 means missing or invalid authority, invalid invitation, or insufficient permission. Stop editing. No permission upgrades are available from the phone.
- 409 means a stale, duplicate, busy or unconfirmed edit. Wait for the refreshed view. Never infer success from a timeout or automatically retry an edit.
- 429 means rate limited. Limit each address to 100 requests per ten seconds, including up to eight pairing attempts per minute. Pairing also has a shared limit of 40 attempts per minute.

An invitation works once for 90 seconds. Open the stream within 12 seconds. Loss of the stream permits no edits and expires the token after 12 seconds at most. A grant cannot outlive the current four-hour listener or mix. Up to four pending and approved clients count toward the limit. Revoke and pair again to change grants.

## Offline checks for web and native clients

Run `node --test --test-concurrency=1 tests/remote-contract.test.mjs tests/remote.test.mjs` with Node 24. The loopback test pairs two clients without a browser Origin and gives them different writable inputs. Both submit the same sequence number. Revoking one rejects its pending edit with 401. Its late acknowledgement cannot complete the other edit. A second approval cannot widen the original grant. The test also checks the exact public rows and meter fields while synthetic guest preview data is present on the desktop side.

The contract test simulates a slow reader. Meter updates can be dropped while a write is blocked. Losing a full view closes the stream and prevents edits until a new stream receives the current snapshot. A native client that reopens the stream within the grace period must match grants by channel ID even when rows move. Discard any pending gestures.

Run `npm run test:phone` to check the browser client. It validates the six-digit string, channel IDs and tags, bounded path counts and per-channel grants. Both 200 and 409 acknowledgements must echo the request sequence with the matching boolean. A malformed reply clears the session. These checks cover the v1 contract for a future Android client. No APK, Android permissions, microphone or LAN connection is involved.

## Boundaries and tests

The remote companion uses a separate socket and a private child-process pipe. The browser observer remains loopback only. TLS and HTTP parsing stay outside the audio process. See [the protocol tests](../tests/remote.test.mjs), [contract checks](../tests/remote-contract.test.mjs), [phone simulator](../tests/remote-phone.mjs) and [isolated integration test](../tests/remote-host.mjs). The design follows the [OWASP REST guidance](https://cheatsheetseries.owasp.org/cheatsheets/REST_Security_Cheat_Sheet.html) and uses [Node HTTPS](https://nodejs.org/api/https.html).
