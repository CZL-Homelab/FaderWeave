# Stage 3 · Routing and live controls

[简体中文](routing-controls.zh-CN.md) · [Home](../README.md) · [Architecture](architecture.md) · [Verification](verification.md)

The Windows 0.10 preview includes these controls. Start with a silent rehearsal. To change a live device, review the replacement in Studio.

| Step | User outcome | Acceptance criteria |
| --- | --- | --- |
| #002 Trace a path | Pick any input and destination, even with the send off. | Separate routing, recent levels, possible gates and an on-demand Windows playback mute reading. A busy bus cannot prove delivery. |
| #003 Follow an app | Keep one strip while its app restarts during this run. | Require consent and one verified instance. Wait on ambiguity or overlap. Never capture the desktop as a fallback or save process identity in a scene. |
| #004 Hold keys | Hold to talk or cough on one assigned input. | Window first, Windows global by choice. Hard mute always wins. Test release loss, conflicts, stop and the unaffected music path. |
| #005 Partial snapshots | Name a selection of faders and send levels. | Compare, apply selectively and undo during a mix. Reject stale targets and preserve concurrent mutes, wiring and effects. |
| #006 Output timing | Delay just the earlier output by a known amount. | Default to zero. Compare synthetic impulses with the untouched output. Drop buffered sound on mute and reset. No automatic acoustic measurement. |

## Mixer layout and navigation (development builds)

Open **Layout** beside Undo and Redo in Studio. Choose **Roomy** or **Compact**. **Assigned only** hides unassigned channels in both the mixer and the graph. Assigned channels stay visible when muted, silent or temporarily offline. Pin a spare strip for a future caller.

Use the checkboxes or right-click a strip to hide it. The layout button shows the visible count and total. The count changes to a warning color when an assigned channel is hidden. **Hiding keeps audio, routing and shortcuts intact.** Use the matrix to check every send, or choose **Show all** to restore the full view. Studio remembers visibility locally by slot for scenes with the same layout and bank sizes. A rehearsal keeps its own temporary channel selection.

Use the small graph button on a strip or in a send row to locate the matching input, bus or send. The mixer button under the graph jumps back to the selected send. Locating a disconnected send leaves it disconnected. Details show a read-only summary of the effect chain. Arrows indicate serial processing and a Parallel label marks merged branches. Edit processors and connections in the effects graph.

## Change a device on a strip or node

While mixing on Windows, click a bound input or output device name, choose another recording or playback device, then select **Review live swap**. Check mute, sends, levels, shortcuts and output delay before **Confirm live swap**. Confirmation opens the new device even if muted. Open routes can transmit immediately. Only the affected path may pause. Names, routing, effects, faders, pan, mute, holds, macros, global shortcuts and timing stay in place. Phones controlling that channel need fresh approval.

Browsing and cancellation leave the mix alone. During recording you can only browse. Failed preparation keeps the old assignment. If a hardware device disconnects, rescan and review **Reconnect** or another device. Save the scene to remember your changes.

The in-window hold-to-mute key still closes the mic in the picker and review dialogs. Push-to-talk cannot open it from those dialogs. While a device is changing, Studio pauses scene saving and history navigation. Level snapshots skip unavailable targets in the preview and reject a stale selection or undo. Unrelated strips remain editable.

When an endpoint is lost, Studio clears its Windows mute reading. Losing the recorded output also interrupts its take, even while the file is opening. Reconnecting requires review and never resumes a recording automatically.

[Ordinary reassignment](desktop.md#change-one-assignment) stops the mix and clears the affected sends, inserts and buttons. First assignment of an imported slot keeps its sends. Applications and loopbacks use the ordinary review.

## #002 · Signal path

From Mixer or Routing, select **Signal path**. Choose either end and jump to the strip or Matrix. The input meter follows input processing, before the fader. A noise gate can attenuate quiet sound. The output reading covers the whole bus after limiting. Neither identifies a speaker at the receiving end. Readings clear after 1.2 s.

Only an open, visible signal trace subscribes to the selected input’s capture, pre-gate and processed peaks. They use the existing meter window and never reach phones or pads. A zero packet differs from a stream that supplied no frames for 1.5 s. Expired readings clear. Input mute can coexist with activity upstream.

During a reviewed Windows mix, **Read input mute** checks the selected capture or loopback endpoint. **Read mute** checks the playback endpoint. One asynchronous read at a time, no stream or volume writes. Refresh after ten seconds or a change of selection. Silent test, application inputs and other platforms have no Windows input reading.

## #003 · Follow app

After reviewing an application input and starting the Windows mix, open **Signal path → Follow app**. Allow one named strip for this run. Exiting a process retires only that input. The strip label describes the original assignment. Replacements use process-tree loopback too. Stop resets consent. Cancel closes a returned stream and leaves the original assignment intact.

The first version requires a single application and no desktop loopback. A worker searches the Windows audio session catalog only while waiting with consent (three seconds between empty attempts) or on manual review. Automatic return needs one newer instance with the same executable path and file identity fingerprint. A conflicting name, recycled PID or several candidates require review. Only verified instances can be picked, with a fresh check of process creation time. **Reconnect once** ends automatic follow, even if it was previously authorized. When the chosen instance exits or a read fails, this input waits for a new decision. Once capture starts, Studio remembers that instance for this run even if a later read fails. A failed activation can be retried. After 64 returns automatic selection pauses. Updated binaries and unavailable identities may require stopping and reassigning. The returning capture uses one 8,192-frame queue. A gap drops buffered audio. No path, consent, process ID or candidate list goes into scenes.

## #004 · Hold keys

Mute the input before starting. In **Signal path → Hold keys** select the assigned input and a talk key, cough key or both. Enable for this run, then unmute when ready. Hold state gates the current matrix independently of macros and manual mute. Disabling the binding mutes the strip first. Bare F8 still stops Studio.

Window keys are the default. Windows global registration is optional. Only while a key is held does the Windows host check its release, using the existing control timer and no hook. Focus loss closes talk and latches an active cough until pressed and released again. Talk expires after 30 seconds even if a release is lost. A registration conflict keeps the gate closed. Linux and macOS use window events and the talk timeout.

## #005 · Level snapshots

In **Signal path → Level snapshots** name up to 16 sets of chosen input, bus and connected send gains. For a headphones-only change, save the music → headphones send, leaving the music fader and chat send unchecked. Select a snapshot to compare current and saved gains. Uncheck any unwanted changes. **Undo last recall** reverses only the gains written by the last application. A later mute stays in place. A changed selected gain, missing assignment or replaced endpoint invalidates the corresponding edit.

Local storage contains titles, slot references, endpoint fingerprints and gains. A snapshot including an app or synthetic source stays in memory for this run. Stop clears its undo and any temporary snapshots.

## #006 · Output timing

In a mix or silent test open **Signal path → Output timing**. Enter 0–250 whole milliseconds on the earlier output and apply. Use **Reset to zero** or stop to clear the setting. For example, leave the slower screen at 0 and set earlier headphones to 17 ms. This is a manual correction. No hardware latency is measured.

The portable mixer delays each contributing send by the same number of samples after its insert, before summing, bus effects and limiting. This moves the bus meter and the post-limiter recording tap too. Closing a mic discards only that send’s delay history. Unmuted dry music stays continuous. Shared dynamics and time-based effects can still change or lose their tail when the sum changes or a mute clears shared history. Resetting or changing an offset can cause a gap or skip on the adjusted output. A discontinuity flushes the affected input.

Only enabled outputs reserve history. At 48 kHz each bank has 8 × 12,000 stereo float frames (750 KiB, up to 5.86 MiB for eight outputs). The control thread allocates before activation and retires a disabled bank after the worker consumes the new plan. Muting resets ring counters in constant time. No audio-thread allocation, extra clock, worker or capture stream.

## Synthetic checks · 2026-12-29

The five controls are implemented in the local Stage 3 build. Use [device-free desktop checks](verification.md#desktop-checks), `npm run test:studio` and `npm run check`. Use `node tests/desktop/browser.mjs --signal-previews` for disposable Chinese previews at 1440 × 900 and 800 × 560. Both sizes fit all five example panels without clipping buttons or scrolling. Longer lists scroll.

The impulse tests at 0, 1, 17 and 250 ms match the requested offset exactly. A changing dry music signal on the same delayed bus stayed sample-aligned to the independent reference during mic mute and reopen. Tests also cover stale playback replies, process ambiguity, one-time consent, release loss, focus followed by repeat keys and selective undo during mute.

Windows x64 MSVC Release, `1d194e6` vs Stage 3 mixer `08714d0`. Five paired rounds alternating build order. The same 8 × 8 scene, all sends open, 48 kHz, 480 frames, 100 warmup and 500 timed blocks per case. The [effects benchmark](../tests/desktop/effects_bench.cpp) used `--alignment`. The disposable baseline harness skipped the denoiser stress case and added maximum and late-block counters. Cells show median round P99 / worst round P99 / maximum block in microseconds.

| Path | Baseline | Delay off | 17 ms on A1 |
| --- | --- | --- | --- |
| Dry | 69.1 / 183.3 / 274.9 | 44.1 / 63.5 / 243.1 | 57.2 / 67.7 / 159.8 |
| Voice + master | 205.5 / 391.0 / 422.9 | 164.9 / 287.6 / 382.1 | 189.2 / 384.5 / 429.1 |
| 64 nodes | 1207.7 / 1731.9 / 2358.7 | 1173.7 / 1265.0 / 1986.0 | 1158.2 / 1583.3 / 2793.5 |

Zero 10 ms overruns and zero resyncs in this test. Checksums with delay off matched the baseline. The median dry block rose from 27.7 to 32.5 µs with A1 delayed. P99 ranges overlapped. These runs establish no general speedup. For 250 changing synthetic packets, `--meter-bench` recorded 5,156 DOM changes on baseline and candidate, 5,656 with `--path-open` for the two extra readouts. Steady and hidden views recorded zero changes.

Unmeasured areas include physical Windows playback and capture, true key registration, real-time call delivery, Linux and macOS native builds, process-tree CPU and power, contention and endurance.

Keep tests synthetic. Compare the same Release build settings with features off and on. Leave real receivers, game workloads and endurance to separate authorized sessions. See the [engineering principles](principles.md).

Interaction references include [Hydra Mixer](https://github.com/TicT4x/Hydra-Mixer#features), [AudioRouter](https://audiorouter.org/manual.html) and [Voicemeeter Potato](https://vb-audio.com/Voicemeeter/potato.htm). These controls are independent Studio implementations.
