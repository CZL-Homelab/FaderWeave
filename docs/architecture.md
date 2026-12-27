# How the two views agree

[Home](../README.md) · [中文首页](../README.zh-CN.md) · [Verification](verification.md)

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

## One-way live connection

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
- With any input soloed, only soloed inputs pass the strip gate. Their ordinary mute can be overridden. Otherwise, mute closes just that strip. The fader floor, send floor, bus mute and bus floor also close their corresponding gates.
- A muted strip can still show a meter. Smoothing, post-fader effects, selected-bus monitoring, drivers and downstream applications can all affect the sound. See the [upstream processing loop](https://github.com/TicT4x/Hydra-Mixer/blob/8e4438a8e7773477827421d7fd02f50e1510835e/src/engine/Engine.cpp#L4312-L4359). Flow animation indicates activity on an open path. It cannot certify privacy.
- Only the synthetic mix labels a call return explicitly. Its echo warning is a teaching example. The observer never guesses a real application's role from its name.

The [graph](../apps/console/graph.mjs) uses three [AudioRouter adaptations](../THIRD_PARTY_NOTICES.md#included-adaptations) for layout, connected-component highlighting and Bézier motion. Above 48 configured sends, selecting a node isolates its immediate sends. A dense 16 × 16 matrix still exposes all 256 pairs. Node positions belong to the tab. Moving a node has no effect on audio.

## Next milestones

| Stage | Exit criteria |
| --- | --- |
| Read-only integration, 0.1.0 | Demonstrate shared views, independent mic and music gates, scene recall after reordering and disconnection using the [offline native probe](../tests/native/README.md). |
| Hardware validation | Check the receiving endpoint, unplug and restore a device, switch sample rates and compare the results with the observer. Record only synthetic, reproducible cases. |
| Controlled edits, proposed | Establish stable source identity and state revisions. Preview a change, reject stale edits, verify the engine's reply and offer rollback before opening a write path. |
