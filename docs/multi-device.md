# A second screen and a multi-mic interview

[简体中文](multi-device.zh-CN.md) · [Windows Studio](desktop.md) · [Architecture](architecture.md)

**Design proposal.** The PC owns the mix. A streamer should be able to lower a game from a phone without leaving full screen. An interviewer should be able to bring in a guest’s phone as one channel without giving the guest control of the mixer.

| Stage | Scope |
| --- | --- |
| 0.4 desktop baseline | Local Windows inputs, application capture, up to 8 × 8 stereo routing, graph, matrix, macros and tray controls. Hydra stays read-only. |
| 0.5 development build | **Interview** uses synthetic signals. **Control pad** opens a second window on the same PC for mute and gain. No real phone, OBS session or microphone is needed to rehearse. |
| 0.6 development build | [Pair a browser](remote.md) on a trusted LAN with per-channel grants. Isolated testing precedes the real-device pilot. |
| 0.7 to 0.9 | [Node studio](node-studio.md) for send and bus effects, parallel reverb within one graph, one bus recording and notes. |
| Desktop source after 0.9 | [Quick panel](quick-panel.md) with three local layouts. Each holds up to eight channel, send or Studio cards. Only mute and gain can be writable. Windows also supports pinning, compact mode and recovery from the tray. |
| Proposed audio work after 0.9 | [Sound and routing roadmap](sound-and-routing.md) for independent monitor mixes, shared effects that respect guest exclusions and synchronized tracks. |
| After 0.9 | Reuse the contract in Android. Treat mobile microphones and return audio as separate permissions and test stages. |

## Proposed Windows virtual cables

The desktop preview can send a bus to an existing virtual cable. In the receiving app, select the cable's recording endpoint. The mixer does not create endpoints in this version.

A future optional driver should create a configurable number of paired playback and capture endpoints. Give each pair a stable identity, a user-facing name and independent routing, gain and monitoring controls. Start with one 48 kHz stereo pair, then measure CPU, latency, isolation and recovery across 2, 4 and 8 pairs before setting a supported limit. Adding or removing a pair must preserve other assignments. Require explicit installation and separate default-device consent. Validate signing, update, rollback and uninstall in a disposable Windows environment before any host pilot.

## A controller beside the game

<img src="images/control-pad-en.png" alt="Local control pad with the guest phone muted and four other input strips open" width="340">

Choose **Interview** in Studio and open **Control pad**. Star an input and an output to group them in **Favorites**. Choose **Lock** to prevent accidental edits. The pad continues to work when the main window is minimized. Clicking a separate Windows window can change game focus. Use global shortcuts to avoid that focus change. This preview uses synthetic levels.

For a smaller set of controls, open **Panel → Game → Edit** on the unlocked pad. Add mic mute, game gain and an output peak, then choose **Done**. Switching layouts leaves the mix and phone permissions unchanged.

On the phone, start with pinned strips for voice, game, chat and player. Keep mute, a fader with a dB readout, small gain steps and the destination meter together. Show **pending**, **confirmed** or **offline** in text. A lost link should blank meters and disable edits while the PC keeps mixing. Keep local stop available. The remote should never need PC focus.

Use one column in portrait and several strips on a tablet. Aim for [44 × 44 CSS pixel touch targets](https://www.w3.org/WAI/WCAG22/Understanding/target-size-enhanced.html), visible keyboard focus and reduced motion. Offer tap-to-select source and destination plus the matrix as [alternatives to dragging](https://www.w3.org/WAI/WCAG22/Understanding/dragging-movements.html). Keep device selection and topology changes on the PC during a show.

### Pairing on a private network

1. **Choose the link on the PC.** Start a separate, opt-in listener on one selected LAN or USB network interface. Keep the existing browser service on loopback and MCP on local IPC. Bundle the UI locally. Require no account, public server, port forwarding or cloud relay.
2. **Establish trust.** Serve the web client over HTTPS with a certificate the browser trusts for the exact host name or IP. A managed LAN can use local DNS and an already trusted private CA. A QR code cannot grant browser certificate trust. Never bypass a warning. If trust is unavailable, keep the PC panel usable and offer a native client that verifies a PC identity scanned directly from its screen. Re-pair on identity changes. See [TLS service identity](https://www.rfc-editor.org/rfc/rfc9525.html).
3. **Approve the device.** Scan a short-lived, single-use invitation or enter the displayed address and pairing code. Rate-limit attempts. Confirm the matching device and requested actions on the PC. Start with view access, grant gain and mute per strip, and authorize a microphone separately. Expire grants at session end and support immediate revocation. Keep secrets out of query strings, logs, scenes and screenshots.

[Android USB tethering](https://audiorelay.net/docs/usb) creates an IP link. The same pairing flow still applies. Check the chosen adapter and local reachability, since some networks isolate peers and a tether can change the PC’s internet route. Keep discovery optional. Offer manual address entry and a clear connection error. A charging cable alone supplies no microphone endpoint.

### One control API for web and Android

Version 0.6 reuses the [local control pad](../apps/studio/control.mjs) projection and revision checks. The [v1 API](control-api.md) uses HTTPS pairing, an authenticated newline-delimited JSON stream and acknowledged POST requests. The [OpenAPI contract](control-api.openapi.json) is shared with future Android clients. Browser sessions require fresh pairing after disconnection.

- Give each request an ID, session, stable target ID, expected revision and absolute value such as **set muted to true**. Deduplicate retries. Reject stale or rebound targets and resync after a disconnect. Never replay queued gestures.
- Return the accepted value and new revision to authorized viewers. Coalesce fader motion and drop stale meter frames first. Keep network work off the audio thread. Exclude scripts, raw macros, device paths, engine start and Hydra writes.

The [offline v1 checks](control-api.md#offline-checks-for-web-and-native-clients) exercise two independent grants, revocation during concurrent edits and projection of meter data while a guest preview is active. Android app behavior, OS permissions and Wi-Fi or USB networking still need device tests.

## Five sources, one interview

Use [AudioRelay’s phone microphone workflow](https://audiorelay.net/docs/windows/use-your-phone-as-a-mic-for-windows) as a reference. Give each sender a separate strip, connection indicator and explicit assignment. The proposed PC graph groups sources on the left and destinations on the right. Moving a node only changes layout. Highlight the selected path, mark blocked sends and flag self-returns before applying a patch.

The [rehearsal patch](../apps/studio/interview.mjs) uses five synthetic strips and four in-memory buses.

| Source | A1 headphones | A2 to OBS | A3 to phone | A4 to tablet |
| --- | --- | --- | --- | --- |
| Local host mic | Yes | Yes | Yes | Yes |
| Guest phone | Yes | Yes | **Off** | Yes |
| Field tablet | Yes | Yes | Yes | **Off** |
| OBS return | Yes | **Off** | **Off** | **Off** |
| Music player | Yes | Yes | Yes | Yes |

Each guest receives a **mix-minus** that omits their own microphone. The OBS return goes to headphones alone. For a future physical setup, use headphones to limit acoustic spill. Application capture keeps the original playback, so disable the A1 player send if the player already uses those headphones. Isolate any OBS cue upstream or on a dedicated playback path. Never feed the OBS monitor or program back into its own input. Avoid [duplicate desktop and application capture](https://obsproject.com/kb/application-audio-capture-guide).

For a stereo handoff, send the program to the playback side of an existing virtual cable and select its recording side in OBS. One stereo mix cannot recover the five original sources. For editing, plan independent feeds to [OBS tracks 2–6 with the program on track 1](https://obsproject.com/kb/multiple-audio-track-recording-guide), or a separate local multitrack recorder. Four destination buses plus five isolated outputs would require nine buses. Add recording taps with explicit mute and consent rules before promising this on an eight-bus mixer.

## Mobile audio and timing

- **Capture.** The web controller needs no mic permission. A browser mic experiment requires [a secure context and user consent](https://developer.mozilla.org/en-US/docs/Web/API/MediaDevices/getUserMedia). On Android, request [local network access where required](https://developer.android.com/privacy-and-security/local-network-permission), then request microphone access only on **Start mic**. Start the [microphone foreground service](https://developer.android.com/develop/background-work/services/fgs/service-types#microphone) while visible, with a persistent stop control. A [camera app can take priority](https://developer.android.com/media/platform/sharing-audio-input) and leave another recorder silent. Test each camera pairing and allow a separate mic device.
- **Transport.** Negotiate one WebRTC connection per sender through authenticated signaling. Use [local ICE candidates](https://www.rfc-editor.org/rfc/rfc8445.html), [DTLS-SRTP](https://www.rfc-editor.org/rfc/rfc8827.html) and mono Opus. Try direct connectivity without external STUN or TURN servers. If blocked, report it and offer USB networking. On loss, silence and flush only that input. Require confirmation before restoring sends.
- **Sync.** [Opus uses a 48 kHz RTP clock](https://www.rfc-editor.org/rfc/rfc7587.html). Independent phones still drift. Use [RTP timestamps and RTCP sender reports](https://www.rfc-editor.org/rfc/rfc3550.html) to estimate each source’s rate against the PC timeline. Bound each jitter buffer, compensate drift with gradual resampling and discard late frames. Keep headphone latency low. For multicamera recording, measure a visible clap at the start and end, adjust each feed’s delay and check lip sync in the recorded file.

## Acceptance stages

| Stage | Evidence required before advancing |
| --- | --- |
| Local rehearsal | Use distinct synthetic signals and memory outputs. Verify both mix-minus exclusions, independent gain and mute, graph and panel agreement, keyboard operation and restoration on stop. Open no devices or LAN listeners. |
| Control simulator | Simulate two clients, duplicate edits, stale sessions, revoked grants and a slow reader. Require one edit per request, no stale writes and uninterrupted local mixing. |
| Private network pilot | With permission, test a phone and tablet on Wi-Fi and USB with internet disconnected. Check certificate rejection, expired invitations, reconnection and revocation. Measure input-to-confirmation latency and PC focus changes during full screen. |
| Audio pilot | Inject synthetic loss, reordering, jitter and opposing clock drift. Track [WebRTC loss and buffer statistics](https://www.w3.org/TR/webrtc-stats/), dropouts and sync error. Then use a disposable OBS session with consenting participants to verify isolated tracks, camera contention, screen lock and cable removal. Confirm each return at its receiver. |
