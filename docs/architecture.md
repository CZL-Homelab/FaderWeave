# How the two views agree

[Home](../README.md) · [中文首页](../README.zh-CN.md) · [Verification](verification.md)

The [engineering principles](principles.md) apply across hosts. Keep audio work bounded, give every resource a lifetime and make optional features cheap when idle. A hidden window can stop painting while the mix and authorized controls stay live.

A mix contains input strips, output buses and one potential send for every input–bus pair. Mixer, inspector, matrix, graph and MCP read the same rules in [mix.mjs](../packages/routes/mix.mjs). Both the demo and the live observer use dB for level settings and integer pan from −100 to +100.

```text
Hydra Mixer (independent Windows process)
  │  authenticated Remote connection on loopback
  ▼
Hydra adapter ──── normalized snapshot, parameter changes, levels and status
  │
  ├── local GET /events ──── browser ──┬── mixer and inspector
  │                                   ├── routing graph
  │                                   └── send matrix
  └── optional local IPC ── redacted snapshot ── MCP stdio tools

Demo tab ── synthetic mix ── same views, local undo and redo
```

## Native Windows mixer

The [desktop host](../apps/windows/main.cpp) loads bundled resources into WebView2 without a listening server. [Studio](../apps/studio/) reuses the console and [translates its gates](../packages/routes/studio.mjs) into a bounded matrix of left and right gains. The [shared bridge](../apps/native/studio_bridge.cpp) parses messages with a [strict, bounded reader](../apps/native/json.cpp), resolves catalog keys, validates dimensions and values, and accepts mix changes only for the current run and increasing revision. A [single-slot picker](../apps/studio/devices.mjs) can browse during a mix. Its live catalog cannot authorize a start. Ordinary reassignment requires a stop, a fresh catalog and explicit review. Windows also supports a separate live swap of one bound hardware endpoint. A saved scene cannot start streams.

```text
Recording endpoint ─┐
Application tree ───┼─ WASAPI capture → strip processing → input meter
Endpoint loopback ──┘                       │
                                     input timeline
                                            │
                        independent send cursors, pan and gains
                                            │
                                      send graph
                                            │
                                 sum per playback bus
                                            │
                                  channel mode + bus graph
                                            │
                           sample limiter → bus meter → WASAPI
                                            └─ optional WAV tap
```

[The audio worker](../apps/native/audio/session.cpp) runs the mix through a [platform backend](#platform-backends). The [WASAPI backend](../apps/windows/audio/wasapi.cpp) requests shared 48 kHz stereo float streams and drains capture packets on endpoint events. Each enabled path reads from a bounded input history on its bus clock. [The mixer](../apps/native/audio/mixer.cpp) corrects small drift with linear interpolation, discards an excessive backlog and primes from fresh samples after a gap. A closed gate clears its cursor. Reopening ramps from zero. Pre-existing samples in a device or downstream buffer can still play.

### Reviewed Windows hardware swap

Only the local foreground Studio page can review and commit a swap. Phones, pads, shortcuts, macros, observers and scene files have no swap command. The [bridge](../apps/native/studio_bridge.cpp) accepts these messages for the current hardware run.

1. A live `devices` request can return a `catalog` with `run` and `scan`. A new scan invalidates the previous review. Browsing alone never opens a stream.
2. `swapReview` carries `run`, `scan`, mix `revision`, `output`, one-based `slot` and exact `from` and `to` keys. The host checks the existing binding and the candidate’s direction and endpoint identity. It rejects an empty slot, application, loopback, occupied endpoint, direct feedback, active recording or pending key transition. A disconnected device may be explicitly reconnected to its own endpoint. A successful review returns a single-use `ticket` valid for 30 seconds.
3. `swapCancel` drops a review for that run and scan. `swapCommit` needs the matching run, scan and ticket. The bridge rechecks foreground, revision and control state. Only one preparation can be in flight. `swapResult` reports success or failure. After success the ticket also marks `levels` and `portStatus` as belonging to the new binding. The unavailable mask uses bits 0–7 for inputs and 8–15 for outputs.
4. The WASAPI owner opens, starts and checks the candidate off the audio thread. It discards the initial capture packet or primes playback with silence. A late candidate expires after six seconds. A driver call can take longer to return. The MTA audio pump exchanges ports at a block boundary under the existing nonblocking control lock, applying the latest gates before I/O. The owner releases retired interfaces on their original thread. Stop signals both workers. Other backends and silent tests keep their single worker.
5. A successful swap resets affected cursors, delay and effect history, including shared bus effects carrying the previous input. Independent input delays keep advancing. The renderer preserves validated logical actions, clears old edits and meter readings, updates pad revisions and revokes phone grants covering the changed channel. A failed preparation retains the old endpoint. A later device failure isolates that hardware path until reviewed recovery.

The pump visits assigned, connected ports in capture-then-render order. A control change, a ready candidate or a lost port sets a work flag. The pump tries the control lock only when flagged and clears the flag only under that lock. A missed try leaves work pending for the next block. Meter publication keeps its own cadence. The WASAPI owner sleeps between requests and releases. If another device fails while cleanup is blocked, the pump still reports the loss and interrupts an affected recording. The owner signals the pump when it can collect the next batch.

An application can publish audio while a mixer edit or device change waits for the next block. Before a cut the pump drains the already available return queue once, outside the control lock. A resetting cursor skips those samples. Other outputs keep their own read positions.

An input's 80 Hz high-pass normally runs once before its FIFO. Resetting that filter globally would disturb an uninterrupted output. Preserving it across a partial cut could leak old samples. For multiple open sends with high-pass enabled, the controller reserves at most one [extra history](../tests/desktop/return_tests.cpp) per additional send. Outputs reopening together share a fresh filter and FIFO. An unaffected output keeps its original samples and clock. Histories can rejoin after the processors reach the same state and an entire ring contains identical samples. Disconnected outputs stop contributing to the filters in use. The session releases the storage after the worker joins.

Optional input processing provides mono fold-down, an 80 Hz high-pass filter, a noise gate and linked stereo compression above −18 dBFS. The gate defaults to −45 dBFS with a 100 ms hold. An imported gate can supply threshold, attack, hold, release and damping. Bus mono or channel swap precedes the −1 dBFS sample limiter. **Silent test** uses the same mixer with synthetic sources and memory outputs. It bypasses device setup entirely.

[The graph compiler](../packages/routes/workflow.mjs) lowers only paths that feed the output. The native bridge independently checks opcodes, input slot order, finite ranges and aggregate limits. [The render loop](../apps/native/audio/effects.cpp) uses preallocated slots and bounded delay storage. Muting invalidates affected processor histories. Notes, positions and recorder nodes never become DSP operations.

[Recording](../apps/native/audio/recorder.cpp) uses a generation token acquired before rendering. Only blocks for the selected bus and take enter the bounded single-producer queue. A separate worker converts stereo floats to PCM24, appends batches, fixes the RIFF lengths and closes the file. A full queue ends the take. The foreground file dialog passes the chosen path directly to the native writer. The UI receives phase, elapsed frames, slot and error codes. A stop request allows the writer to drain. Cancellation of a stalled storage driver is best effort.

The desktop Hydra view uses a separate [WinHTTP reader](../apps/windows/hydra.cpp) and the shared protocol decoder. It cannot run beside native mixing or forward arbitrary writes. The local Node service and MCP reader below belong to the browser workflow.

### Platform backends

The shared code in [apps/native](../apps/native/) owns the session state, device order, mute rules, recording queue and error locations. It never includes a system header. A platform host depends on it, never the reverse.

A platform implements one small [Backend](../apps/native/audio/backend.hpp) to open, start, wait on, read, write and close the reviewed devices. Samples pass only through its `Feed`, so every backend shares the same post-limiter recording tap. Native error codes are translated at this boundary. The [backend tests](../tests/desktop/backend_tests.cpp) drive the live path with a scripted backend and no devices.

The [shared bridge](../apps/native/studio_bridge.hpp) checks every renderer request and owns the session. A host derives from it to add file dialogs, system shortcuts and optional observers. The [Windows bridge](../apps/windows/bridge.hpp) is one example. A hook left out means the feature reports as unavailable.

The [PipeWire backend](../apps/linux/audio/pipewire.cpp) runs on Linux. Each stream names one reviewed device and forbids fallback, reconnection and later moves. The worker also checks the server's link list, because a session manager makes the final connection. Two devices with the same name count as unavailable. An application is identified by its process and stream, so a program with several streams appears once for each. Media titles never reach the interface.

The [Core Audio backend](../apps/macos/audio/coreaudio.cpp) runs on macOS. Each device callback only copies samples into a bounded queue. One worker converts sample rates and mixes, so system settings such as the device rate stay unchanged. It needs macOS 14.2, where process taps can read one program or one output without a driver. FaderWeave leaves its own sound out of an output capture. A Bluetooth headset that changes its rate is opened again on the same device, with a limit on repeats. Losing a device or program ends the run. Opening a microphone waits for the permission prompt on the worker, so stop still works. A refusal ends the start with an error. macOS cannot report a refusal to record other programs, so those inputs stay silent. All system calls sit behind [one small interface](../apps/macos/audio/hal.hpp), which tests replace with simulated devices.

The renderer reaches its host only through [host.mjs](../apps/studio/host.mjs), which also lists what each host supports. Missing features are hidden. Platform wording sits at the end of [messages.mjs](../apps/studio/messages.mjs).

The [Linux window](../apps/linux/desktop/studio.cpp) uses Qt WebEngine. A private URL scheme serves only the embedded files, with the same content policy as on Windows. The [page layer](../apps/linux/desktop/page.cpp) refuses other addresses, later navigation and every browser permission. The page can reach one object that passes text. All hosts run the same [self-test](../apps/native/self_test.hpp).

The [macOS window](../apps/macos/desktop/studio.mm) uses AppKit and the system's WebKit. Its [page layer](../apps/macos/desktop/page.mm) follows the same rules with its own private URL scheme. While audio runs, a process activity keeps timers on time behind other windows, and a menu bar icon offers controls. Both end with the run.

**Silent test** needs no backend. Without one, a session refuses to start a live mix.

### Import and local controls

The [import dialog](../apps/studio/import.mjs) holds a candidate until the user applies it. The [XML decoder](../apps/studio/voicemeeter.mjs) accepts bounded UTF-8 files, rejects DTDs and external entity declarations and reads primary strips and buses separately from auxiliary records. The resulting mix has at most 64 sends. Studio converts absolute layer levels to relative send gains before the mixer combines strip, send and bus gain.

An imported slot begins unassigned. The user can request an exact match for a physical device name during preview or choose a device later. On the first assignment, Studio preserves pending sends and binds associated buttons. Ordinary reassignment of a bound slot invalidates those sends and buttons. A scene omits application process bindings and their active sends and buttons.

[Macro buttons](../apps/studio/macros.mjs) resolve a limited set of actions against the current mix. A send references both its input and its destination. Studio checks all requests and device bindings before changing any value. An imported pair of opposite switch assignments becomes a toggle of the current state. XML, button titles and request text stay in the renderer. See [compatibility and examples](desktop.md#import-voicemeeter-xml).

### Background controls

[Studio](../apps/studio/shortcuts.mjs) selects buttons with explicit global permission and assigned targets for the current run. The [Windows host](../apps/windows/hotkeys.cpp) validates each combination, uses `RegisterHotKey` with repeat suppression and reports accepted shortcuts back to Studio. It releases registrations on stop. The [Linux host](../apps/linux/desktop/shortcuts.cpp) asks the GlobalShortcuts portal instead. The desktop owns the keys, may ask the user and can change its answer later, so buttons stay **Pending** until it replies. Each list gets its own portal session, which closes on stop. Fresh identifiers, run and registration checks, and event serial numbers guard against stale messages. The [macOS host](../apps/macos/desktop/hotkeys.cpp) registers exclusive Carbon hot keys, which need no accessibility permission. No keyboard hook is installed.

When exactly one selected button toggles a single input mute, Studio shares its slot and mute state with the host. The [tray](../apps/windows/tray.cpp) and shortcut can both trigger that action. The bridge closes the input’s sends while waiting for Studio to acknowledge the change. If an action times out, the host stops the mix. The mute control affects Studio routing only.

When minimized to the taskbar or hidden in the Windows tray, the host hides WebView2, skips local meter delivery and checks steady-state mix status less often. The audio worker continues independently. The host stops its polling timer when idle. The [optional benchmark](verification.md#optional-mixer-benchmark) exercises the mixer core separately from the UI and devices.

The public executable has no login trigger or machine-specific profile loader. Launch, import and recall all leave the mixer stopped. Keep personal startup automation, local scenes, keys and endpoint mappings outside the source tree and distribution. They do not grant permission to start audio. Desktop resources come from the [explicit asset list](../scripts/desktop-assets.mjs).

### Local control pads

Each open [Windows pad](../apps/windows/pad.cpp) owns one WebView2 controller in Studio’s environment. Windows limits the session to two pads, created on demand and released on close. All pages load from the embedded resource table. Each accepts its own fixed navigation URI. The pad cannot send a native mixer request. The host forwards short control messages to [the owner](../apps/studio/control.mjs), which verifies current run state, revision, timestamp, assignment and requested change. Accepted edits follow the same history and audio path as local controls. Starting or stopping, device selection, routing, solo, scripts and Hydra writes are outside this protocol.

The channel banks receive assigned channel aliases, gain, mute, path counts and peaks. The [quick panel owner](../apps/studio/panel-owner.mjs) narrows this projection to selected fields. It checks the active layout, editor, lock and read-only flags on every edit. [Saved bindings](../apps/studio/panel-layout.mjs) are local to Studio. No endpoint identity, transport credential or macro data crosses to the pad. The phone link does not install a panel owner.

Windows selects the message route from the owning WebView. Both links allocate from a shared revision counter and keep separate locks, drafts and layout storage. The host admits up to 512 characters only for a local layout save. The owner rechecks the parsed operation. Other requests stay capped at 256. A short caption or card size cannot grant access.

The [field list](../apps/studio/panel-fields.mjs) limits cards to channels, sends, rack summaries, read-only effect parameters and Studio status. Sends bind both endpoints. Studio sends recording phase, bus code and whole seconds separately from the control revision so a clock update cannot cancel a mute. Stereo peaks and full-scale flags use the existing meter snapshot. A visible load card opts into audio worker timing for one run. Both pads share one meter poll and worker subscription. Timing ends when the last visible load card disappears or its pad enters Edit. The phone keeps its original control schema.

Processor identity lives in a [weak map](../packages/routes/workflow.mjs). Explicit edit and history copies retain the original node references. A new processor, scene, preset or paste starts with new identities. Node numbers can be reused for cables. Panel resolution checks the instance, run, scope, type and endpoint assignments before showing a setting. Stored processor cards are inert descriptions. Processor identities, knob values and graph annotations stay out of the layout file.

**Locate** accepts only a visible, saved parameter card on the unlocked local pad. Studio checks the revision, run and time, resolves the binding again and verifies the live instance in the editor before selecting a node. The request contains no scope or node number. A new pad handshake invalidates previous requests. Pending edits or another modal block the jump. Only a successful selection requests foreground activation, which is suppressed during hidden tests.

Pad meters are capped at 10 updates per second. Steady readings use a heartbeat and a stalled feed clears after 1.25 seconds. During steady mixing with Studio hidden, [all desktop hosts](../apps/native/panel_meters.hpp) poll every 125 ms when a visible pad needs meters. An approved phone can independently request meters on Windows. Without demand Studio checks status every 250 ms. No audio worker depends on this timer.

## One-way Hydra connection

1. [start.mjs](../start.mjs) prompts locally for a code. The [observer](../adapters/hydra/client.mjs) connects to `ws://127.0.0.1:6981/ws` by default. It sends `hello` and, after successful authentication, `meters` with `on` set to true. There is no general command transport.
2. A complete `state` replaces the current directory of known parameters. [The decoder](../adapters/hydra/protocol.mjs) validates slot identities, bus labels and ranges, then keeps only fields needed by the views. A `p` update must validate as a whole before any bound value changes. Additional plugin and dashboard data are ignored.
3. Meter type 1 carries one left, right and mute triple per displayed input, then per displayed bus, in **snapshot order**. The scale spans −60 to +6 dBFS. The `s` message supplies sample rate, block size, load and master-device status.
4. The [local service](../services/local.mjs) serves a fixed list of resources on IPv4 loopback. A fresh browser key in the URL fragment is moved into tab session storage and removed from the address bar. Authorized readers receive newline-delimited JSON. The optional [MCP reader](mcp.md) has a different key and a narrower response.
5. After 1.5 seconds without a meter frame, peaks go blank. Five seconds without upstream status invalidates the connection, even with active meters. A transport failure clears the mix and retries with backoff. Authentication rejection, an access-code change, a full or blocked server, or incompatible data stop automatic retries.

Protocol references at the [pinned Hydra revision](../third_party/upstreams.json) include [local dashboard startup](https://github.com/TicT4x/Hydra-Mixer/blob/8e4438a8e7773477827421d7fd02f50e1510835e/src/ui/MainComponent.cpp#L733-L758), [authentication](https://github.com/TicT4x/Hydra-Mixer/blob/8e4438a8e7773477827421d7fd02f50e1510835e/src/remote/RemoteServer.cpp#L388-L448), [frames](https://github.com/TicT4x/Hydra-Mixer/blob/8e4438a8e7773477827421d7fd02f50e1510835e/src/remote/RemoteControl.cpp#L468-L574) and the [update cadence](https://github.com/TicT4x/Hydra-Mixer/blob/8e4438a8e7773477827421d7fd02f50e1510835e/src/remote/RemoteControl.cpp#L888-L917).

## Slot identity and scene changes

An input ID such as `in2` is a slot. An output has a protocol code such as `B1`, an internal ID such as `bus.B1` and a Hydra display label such as `V1`. Hardware buses use `A` codes and `H` labels.

A selected input can follow a rename or move if the source description is nonempty, assigned and unique in both snapshots of the same connection. A missing or ambiguous source clears focus. Output selections are cleared on a new full snapshot because there is no comparable endpoint identity. Reconnection starts with no selection. These heuristics cannot identify two devices with identical descriptions.

**Why compare complete snapshots?** Hydra can report parameter changes before the new slot labels. [Scenes store parameters by slot](https://github.com/TicT4x/Hydra-Mixer/blob/8e4438a8e7773477827421d7fd02f50e1510835e/src/state/Scenes.h#L6-L17). In the native fixture, a voice source moves from input 2 to 1 together with its send. Recalling the old scene restores the send on input 2, which now contains playback. The inspector keeps following the voice source while the graph shows playback feeding V1.

FaderWeave compares the configured sources of each shared bus across successive full snapshots, ignoring order and using slot IDs to disambiguate duplicate or unassigned sources. Changed buses appear in a review banner with a shortcut to the matrix. It stays until dismissed in the tab, the bus disappears or the connection resets. This comparison catches changes between snapshots, including intentional ones. It cannot attribute changes to a specific action or detect every transient reroute.

## How to read a path

- A disabled send has no line. A configured send is dashed if an input, send or bus gate blocks its steady-state path. The matrix keeps all pairs, including disabled sends.
- With any input soloed, only soloed inputs can pass the strip gate. In Hydra and its browser simulation, solo can override a strip mute. In Studio, a muted input always stays closed. The fader floor, send floor, bus mute and bus floor also close their corresponding gates.
- A muted strip can still show a meter. Smoothing, post-fader effects, selected-bus monitoring, drivers and downstream applications can all affect the sound. See the [upstream processing loop](https://github.com/TicT4x/Hydra-Mixer/blob/8e4438a8e7773477827421d7fd02f50e1510835e/src/engine/Engine.cpp#L4312-L4359). Flow animation indicates activity on an open path. It cannot certify privacy.
- Only the synthetic mix labels a call return explicitly. Its echo warning is a teaching example. The observer never guesses a real application's role from its name.

The [graph](../apps/console/graph.mjs) uses three [AudioRouter adaptations](../THIRD_PARTY_NOTICES.md#included-adaptations) for layout, connected-component highlighting and Bézier motion. Above 48 configured sends, selecting a node isolates its immediate sends. A dense 16 × 16 matrix still exposes all 256 pairs. Node positions belong to the tab. Moving a node has no effect on audio.

## Insert graphs

[Studio](../packages/routes/workflow.mjs) accepts one stereo DAG per send or bus. Validate the entire patch first, including disconnected islands. Starting at its output, prune unreachable processors and bypassed branches. Only numeric operands, effect kinds and bounded parameter tuples reach the native bridge. Slot zero is the gated source. Every other operand names a preceding instruction. An unconnected output compiles to silence. The graph editor has independent history so undoing an effect cannot undo a later remote mute.

The [native effect engine](../apps/native/audio/effects.cpp) validates instructions and compiles coefficients on the control thread. It runs send inserts on each bus clock after existing gain and pan. Bus inserts follow the sum and bus mode, before limiting. A closed branch, rewire or discontinuity clears affected history. A zero-wet delay, reverb, chorus, flanger, phaser, two-tap echo or short convolution is also a local bypass boundary on the direct Engine path: it clears only its own state and history once, passes normal dry samples exactly, keeps nonzero wet edits continuous and leaves other routes untouched. The no-insert path still reads the timeline directly into the destination. Scene notes and untrusted display strings stay out of the plan.

When an edit changes rack order, the control thread reserves the previous processor and history slots for unchanged racks first. A hard close survives any later rewire before the next audio block. The [two-tap echo and short convolution](node-studio.md#live-echo-and-short-convolution) use one existing history slot each. The echo interleaves the two feedback lines. The convolver reads the [fixed stereo response](../apps/native/audio/early_reflections.hpp) in slices shorter than its first reflection. Both invalidate history with counters, without clearing a full delay line on the audio thread.

The [Interview comparison](voice-ir.md) builds independent wet returns on a private B copy. Only this comparison combines sends across voices. It reuses the live echo instruction and room coefficients. No preview buffer or processing state is shared with the running engine. The comparison strips session alignment banks. Within a render, send inserts precede output alignment, aligned samples feed the detectors and returns, and the dry and wet signals join before bus inserts.

## Phone control

The [optional companion](../services/start-remote.mjs) hosts only the [phone client](../apps/remote/) and [v1 endpoints](control-api.md) on one selected address. Local rehearsal stays on IPv4 loopback. A private LAN address requires HTTPS. The observer, Hydra and MCP are separate. A normal launch creates no companion or listener.

Studio launches stopped. After an explicit invite, Studio sends projected views over a bounded, inherited pipe. The companion handles the network off the audio thread. The device grant, run, invitation generation, sequence, revision, target and absolute step are checked across the two processes. The [shared controls](../apps/studio/control.mjs) also reject edits during local previews. A single meter message serves all viewers. A slow reader can miss meters without backpressuring the mixer. Background sampling rises to 8 Hz only when needed by a second window or approved phone. Stream loss, a stalled upstream, revocation and a stopped run all invalidate control.

## Next milestones

Prioritize a [single audio canvas](sound-and-routing.md) with inline processor controls, shared visibility, frame selection and reversible batch changes. The [Chinese roadmap](sound-and-routing.zh-CN.md) tracks the same acceptance criteria. The matrix and validated per-send and bus programs remain the audio authority.

| Stage | Exit criteria |
| --- | --- |
| Read-only integration, 0.1.0 | Demonstrate shared views, independent mic and music gates, scene recall after reordering and disconnection using the [offline native probe](../tests/native/README.md). |
| Independent Studio, 0.2.0-dev | Build a [Windows app](desktop.md), exercise the mixer in memory, verify both views and keep the Hydra observer read-only. |
| Preset import, 0.3.0-dev | Preview an 8 × 8 mixer, test imported routing and local buttons in memory, preserve sends on first assignment and invalidate affected bindings on reassignment. |
| Background controls, 0.4.0-dev | Keep global shortcuts opt-in, handle conflicts and stop from the tray. Release registrations on stop and keep the Hydra observer read-only. |
| Interview and secondary controls, 0.5.0-dev | Rehearse five independent sources, verify mix-minus returns, operate a second local window and [test three synthetic scenarios](virtual-testing.md). |
| Phone control, 0.6.0-dev | [Pair](remote.md) over HTTPS and exercise the [v1 contract](control-api.md) in isolation. A real-network pilot is pending. |
| Node studio, 0.7 | [Edit stereo effect graphs](node-studio.md), split, mix, compare, annotate and recall them. |
| Effect library, 0.8 | Combine 24 processor types with bounded history and monitor the final bus peak. |
| Recording, 0.9 | Record one post-limiter output after local confirmation. A worker drains a bounded 65,536-frame queue into a new WAV. |
| Custom quick panel, 0.10 | [Arrange channel, send, processor and status cards](quick-panel.md) in three saved layouts. Windows supports compact mode, reversible pinning and tray recovery. Use Locate to return to the original processor and parameter. Two Windows pads can use independent layouts, locks and window bounds. All pads support short names and sizes. |
| Themes and appearance, 0.10 | [Preview four palettes, customize an accent or select palettes for system light and dark modes](themes.md). Studio, pad and console support validated local JSON. The pad can follow Studio or choose its own theme. The phone keeps a separate built-in preference. |
| Sound and routing, 0.10 | Compare speech at matched loudness and inspect programme loudness and true peaks in Interview. Use [two-tap echo and short convolution](node-studio.md#live-echo-and-short-convolution) on a live send or bus. Reusable templates and synchronized recording taps remain on the [roadmap](sound-and-routing.md). |
| Single canvas, 0.11 development | [Separate unconnected drafts from inserts](canvas-verification.md), preview bulk wiring, adjust parameters in place, group and restore mixed states. Keep graph undo independent of mic mute. Review XML effects and route a [media source](media.md) without changing the boot policy. |
| Routing and live controls, Stage 3 | [Diagnose paths, follow apps, hold keys, recall levels and align outputs](routing-controls.md) with synthetic recovery tests. |
| Android, later proposal | Reuse the control contract and test [multi-device operation](multi-device.md) on Wi-Fi and USB. Treat phone audio as a separate capability. |
| Hardware validation | Check the receiving endpoint, unplug and restore a device, switch sample rates and compare the results with the observer. Record only synthetic, reproducible cases. |
| Device compatibility | Exercise more capture and render formats, overlapping process trees and driver clock combinations before broad distribution. |
