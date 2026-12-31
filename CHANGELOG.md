# Changelog

User-visible changes are grouped by version. Preview builds can change before the first stable release.

## 0.11.0-dev · In development

- Pin a group from its header or press P to hold the frame in place while editing the cards inside it.
- Branch at a reroute to share the upstream bends within a send or bus. Review the affected ports and outputs before changing the source. Undo restores the wires and bends together.
- Move frame contents by position, including newly enclosed cards and reroutes. Save reusable groups with internal links, select a navigation mode and use smart guides. Customize card shapes, colors and the dashed bypass tint. [Large boards](docs/canvas-verification.md) update moved endpoints and minimap items incrementally, and the [render-budget check](docs/canvas-verification.md) records that unchanged renders skip wire remeasurement.
- [Choose strip spacing, hide or pin channels and locate a send in either view](docs/routing-controls.md). Hiding a channel leaves its audio, recording and shortcuts active.
- [Right-click the graph](docs/node-studio.md) to add a processor, inspect a node or build a parallel branch. See send inserts on the routing canvas.
- Add unconnected drafts on the background. Drop cables to branch, preview changes to all destinations and drag reroutes. [Keyboard and pointer checks](docs/canvas-verification.md) cover cancellation, selection, paste, pinning, collapse, link visibility and minimap navigation.
- Select effects, make a frame with Ctrl+G, bypass with Ctrl+B or silence with Ctrl+M. Inspect parallel branches and edit parameters on the same canvas. Keep a copy of old scenes before saving new fields for use with earlier builds.
- Review [Potato effect imports](docs/node-studio.md) and update compatible routes without replacing assignments. The voice color pad uses an independent approximation.
- Route a [Windows media input](docs/media.md) from a local file or an approved HTTPS audio file.
- The Windows taskbar and tray now use the same status mark.

## [0.10.0-dev](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.10.0-dev) · Windows desktop preview

- The unsigned x64 ZIP and matching source use [622012bd](https://github.com/CZL-Homelab/FaderWeave/commit/622012bdfa2bfc31e78a6a9f74cdced1ed5e7db4). [Verify the download](docs/desktop.md#download-and-verify) and start with Silent test.

- Open **Help & version** in Studio to identify the build channel, version and [source revision](docs/desktop.md#build-identity). In Windows 0.10, **×** hides Studio while mixing and recording continue. Press **F8** in the app to stop, or exit from the tray.
- [Follow an application](docs/routing-controls.md#003--follow-app) for one run, trace a send, hold to talk, recall selected levels and align outputs. A recycled process ID needs review even after a capture read error.
- Set up two independent [control pads](docs/quick-panel.md) and [choose a theme](docs/themes.md). Check [programme loudness](docs/programme-meter.md) during Interview and compare one listener's synthetic mix at a time.
- The [Windows tray](docs/desktop.md#global-shortcuts-and-the-system-tray) keeps the FaderWeave mark when you mute. Separate corner badges show input mute, recording, stop and engine failure.
- [Swap a Windows recording or playback device](docs/routing-controls.md#change-a-device-on-a-strip-or-node) on one running channel after review. Keep its routes, processing, levels, mute, timing and shortcuts. Other channels continue if that device disconnects.
- [Both Windows panels](docs/quick-panel.md) keep their own normal and compact sizes when a display disappears. The remaining screen's scale and window borders determine the restored content area.
- The mixer skips idle exchange checks and disconnected hardware. Stopping retains a completed device change, and reconnecting applications keep queued samples out of a newly opened route. [Synthetic session checks](docs/session-cost.md) compare background and visible operation.
- A partial cut keeps an uninterrupted high-pass send intact. Both [Windows panels](docs/quick-panel.md) suspend affected processor cards during a device change. Failed changes restore valid controls. A different endpoint requires a fresh binding.
- Add [two-tap echo and short convolution](docs/node-studio.md#live-echo-and-short-convolution) to a send or a bus. The two feedback paths share one delay slot. The fixed stereo response accepts no files. Removing a different insert preserves the tails on an unchanged path.
- Compare [voice echo](docs/voice-echo.md), reverb and [early reflections](docs/voice-ir.md) in parallel for each Interview listener. The private B preview leaves the live graph, guest exclusions and original recorder taps intact.

## [0.9.0-dev](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.9.0-dev) · Windows desktop preview

- Download the unsigned Windows x64 ZIP, matching source and SHA-256 checksums for [ca444483](https://github.com/CZL-Homelab/FaderWeave/commit/ca444483b073da61daf6eb6a6bd37c04a6dc1651). [Studio starts stopped](docs/desktop.md#download-and-verify) and asks you to choose and review hardware before mixing.
- Add a recorder to an output bus. Explicitly confirm a new local WAV file to capture one post-limiter stereo mix at 48 kHz and 24 bits. A scene retains only the node.
- Monitor elapsed time in Studio. Stop recording without stopping playback from the canvas, mixer or tray.
- Keep disk writes on a separate worker and report short writes, queue overflow, size limits and interrupted takes. Prevent a previous block from entering a new take.

## 0.8.0-dev

- Expand the library to 24 processors and 11 effect templates. Shape a six-band EQ directly on its response curve or adjust two parameters together on the XY pad.
- Copy a graph between sends and buses, monitor the bus output while editing and avoid painting hidden meters.
- Reset effect memory on rapid mute and reopen. Add a repeatable, device-free benchmark for the native render loop.

## 0.7.0-dev

- Build an effect graph on a send or a bus. Add notes, branch and sum stereo signals, rearrange nodes, compare dry and processed sound, and save graphs with local scenes.
- Run ten processor types in bounded native programs. Preserve mute priority and exclude presentation data from DSP and remote messages.
- Adapt LiteGraph ordering and node placement from the ComfyUI frontend under MIT.

## 0.6.0-dev

- Pair a [phone browser](docs/remote.md) with a short-lived QR and desktop approval. Use a trusted HTTPS certificate for LAN access or rehearse on loopback.
- Authorize channels per device, star controls, lock touches and monitor up to 16 rows. Stop sharing independently of playback. No phone audio is captured.
- Publish the [v1 control API](docs/control-api.md) and [OpenAPI schema](docs/control-api.openapi.json). Limit background meter traffic and test the full loop with a hidden Windows host.
- Plan [effects, recorder taps and notes](docs/node-studio.md) for the 0.6.5 stage before Android.

## 0.5.0-dev

- Open a [second window](docs/desktop.md#control-pad) on the same PC. Pin inputs and buses together, monitor levels, lock touch controls, mute and adjust gain in 1 dB steps.
- Rehearse an [interview](docs/desktop.md#interview-rehearsal) with independent synthetic sources, two guest returns, monitoring and a program feed. Stop to restore the draft.
- Select and edit a send directly in the graph. Trace a single channel, pan, zoom around the pointer and keep node positions stable while patching.
- Check output samples in [three device-free scenarios](docs/virtual-testing.md). Reduce per-sample work on stereo buses below the limiter threshold.
- Document the proposed [web, Android and microphone transports](docs/multi-device.md). The desktop control pad stays on the host PC.

## Previous development build · 0.4.0-dev

- Enable [global shortcuts](docs/desktop.md#global-shortcuts-and-the-system-tray) per button in the XML preview or **Macros**. Window shortcuts remain the default. Studio reports conflicts, supports manual retry and releases registrations when mixing or a silent test stops.
- Minimize to the Windows system tray to keep mixing. Restore Studio, stop the engine or exit from the icon. A single eligible input mute toggle adds a status icon and menu control for that Studio input.
- Reduce background meter updates and idle timer activity. Compare the mixer’s synthetic workloads with the [optional benchmark](docs/verification.md#optional-mixer-benchmark).

## Previous development build · 0.3.0-dev

- [Import Voicemeeter XML](docs/desktop.md#import-voicemeeter-xml) into a stopped Studio draft. Preview mixer settings and MacroButtons separately or together. Keep imported sends through the first manual device assignment.
- Mix up to eight inputs to eight buses. Check imported routes, mono, channel swaps and approximate noise gate settings with synthetic signals in **Silent test**.
- Use up to 12 [macro buttons](docs/desktop.md#macro-buttons) for local mute, solo, gain and send changes. Shortcuts work inside Studio. F8 remains available to stop the engine.

## Previous development build · 0.2.0-dev

- [Windows Studio](docs/desktop.md) mixes up to eight inputs to four independent playback buses at 48 kHz. Choose recording devices, applications or whole-device loopback. Review assignments before starting. Use F8 while focused to stop.
- Edit sends in the mixer, matrix or graph. Save local scenes, shape input signals with three optional processors and check the bus limiter. In Studio, mute wins over solo.
- Exercise the native engine in **Silent test** without devices. Observe Hydra separately from the same window with read-only controls.
- Build the unsigned desktop app from source. Application capture retains original playback. External virtual endpoints require an existing driver. The v0.1.0 downloads remain browser-only.

## [0.1.0](https://github.com/CZL-Homelab/FaderWeave/releases/tag/v0.1.0) · Preview

### Added

- A bilingual mixer, routing graph, matrix and shared inspector for tracing signals through one mix.
- An offline simulation with three scenes, editable sends, mute and solo controls, undo and redo. An independent HTML file runs without Node.
- Read-only observation of Hydra Mixer v0.8.8 through its local Remote interface. Source tracking, scene-change warnings and stale-data clearing keep both views aligned.
- Optional read-only MCP tools for anonymous channel settings, routes and meters. Live requests use local IPC and receive authenticated, encrypted snapshots.
- Synthetic browser coverage and a Windows test peer for the upstream Remote server and DSP.

### Known limits

- No audio capture, playback or live mixer edits in FaderWeave. Hydra runs separately.
- A source description can be ambiguous. Verify physical routing and privacy at the receiver. Hardware and live-call validation are [still pending](docs/verification.md#hardware-checklist).
