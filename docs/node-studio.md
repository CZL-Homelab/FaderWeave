# Audio workflows on the canvas

[简体中文](node-studio.zh-CN.md) · [Architecture](architecture.md) · [Interview routing](multi-device.md)

**The 0.11 development build puts routes and processors on one canvas.** Follow the wires from inputs through parallel branches and bus sums to outputs. The mixer shows essential controls and read-only effect summaries. The public 0.10 preview uses the earlier editor. Each session starts with one canvas. Layout has an optional legacy compatibility check for the current session.

## Work on one canvas

| Task | Gesture |
| --- | --- |
| Place a draft | Double-click the background, press Tab or use its context menu. Choose a send or bus. Search by English or Chinese terms, category or alias. Use the arrows and Enter to create an unconnected node. Esc goes back or closes search. Drafts count towards node limits. |
| Insert | Double-click or right-click a wire to insert before its destination port. The add button below the graph inserts on the current send. Right-click a processor to insert before all its destinations or create a dry/wet split with A and B levels. Live paths change on commit. |
| Patch | Drag between ports or click each end in one send or bus. Drop an output on empty space for a new branch. Existing destinations stay connected. Drop a free input on empty space to search for an insert on that port. Shift-drag a segment to branch. Cancel or blur to leave wiring intact. |
| Move and unplug | Drop an output on a compatible card to use its first free input. Drag a wired input to a free input or compatible card to move the destination, or onto an output to change the source. Dropping it on empty space retains the original connection. Shift-drag an output onto another output to preview moving all destinations. Ctrl+Alt-click an input to unplug or an output to preview disconnection. Delete or Backspace on selected effect wires removes just those wires. Disconnect send turns off the entire send. |
| Reroutes | Alt-click an effect cable to add a bend. Hover over it and drag the right socket to a free input or the background. Shift-drag a bend or a cable segment to branch. A segment keeps only the bends upstream of it. On the same send or bus, both wires share the bends up to that point. Drag a shared bend to move both lines. Alt-right-click removes the bend and leaves the connections intact. Independent bends can overlap without joining. |
| Change a source | Drag the left socket to a compatible output. For a shared bend, review the destination ports and affected outputs before confirming. Esc cancels. One undo restores the wiring and bends together. Other cables from the old source stay connected. |
| Cards and cables | Right-click a wire to find either end. L toggles link visibility, P pins positions, Alt+C or double-clicking a title collapses cards while preserving ports and power. These card options last for the current workspace. |
| Adjust | Drag values, hold Shift for fine control or step with arrows. Click a number or press Enter to type. Enter commits and Esc restores. Drag the Voice color XY pad to adjust balance and brightness. Double-click a channel for settings. |
| Select and clone | Ctrl-click or Shift-click toggles membership. Ctrl+A selects effect cards. Start a Ctrl-drag rectangle, then hold Shift to add or Alt to subtract. Esc restores the initial selection. Drag titles to move, Shift to snap to grid and Alt to clone. |
| Mixed selection | The rectangle selects overlapping cards, fully enclosed frames and reroute points inside it. An otherwise empty selection picks intersecting wires without Shift or Alt. Ctrl-click wires and reroutes to toggle them individually. Drag a selected card to move each member once. Delete preserves hardware channels and send switches. |
| Resize | Drag any corner of an input, output, effect or note. Shift snaps to grid. Esc cancels. Double-click a grip or choose Reset node size from the context menu. The XY pad and note editor expand with the card. Pinned and collapsed cards retain their size. |
| Align and size | Drag a selection edge or corner to resize cards while preserving gaps. Open Align and size above the selection for six alignments, two distributions and matching widths or heights. Distribution requires three or more cards. A pin blocks selection resizing and distribution. |
| Frame | Ctrl+G frames the selection. Right-click the background to add an empty group. Drag the header or resize from any corner. Double-click the title to rename. Select the header and press Delete or use Ctrl+Shift+G to ungroup and keep the contents. Hold Ctrl while dragging to move only the frame. |
| Pin a group | Click the pin in its header, use the header menu or select the frame and press P. A pinned frame stays in place and cannot be resized. You can still move and edit individual cards. The local layout remembers the frame pin. Click again to release it. With a frame and cards selected, P toggles each explicit selection once. |
| Membership | A node joins when its center enters the frame and leaves when its center exits. Reroutes travel by their point and other frames by full enclosure. Pinned cards stay put. A smaller enclosed frame stays reachable when headers overlap. Shift-select frames and cards to move them together. Shared items move once. A single edge constraint keeps the group together even with guides off. Group switches act on visible processors only. |
| Templates | Right-click a frame title or a selection to save. Open Templates, choose a separate send or bus per section and place the draft. Only internal links, settings, relative layout, sizes, styles and notes are copied. Wire the new cards yourself. Up to 24 templates and 512 KiB stay in this browser profile. |
| Compare revisions | Save two versions under different names. In **Templates**, select the original and choose **Compare revisions**. Select the second V1 snapshot to see field changes and added or removed internal wires. Select a section or **Group** to narrow the list. **Hide layout and style** hides positions, sizes, colors and shapes. Note text and wires remain visible. Filtered counts show visible changes out of the total. Changing the second template clears the filters. Sections match by position and nodes by local ID, so saving in a different order can change the matches. **Back to templates** restores your destination choices. Comparison never writes to the library or places effects. |
| Style | Right-click a channel, effect, note or frame to pick a color and a round, square or diagonal corner style. A translucent purple tint and dashed border mark bypass. Change tint and opacity in Appearance. These are local preferences. |
| Bypass or mute | Ctrl+B bypasses and Ctrl+M silences the selection. Repeat when all are set to clear them together. Ctrl+Z restores mixed states. Frame buttons can restore prior states on a second press. Use the menu for explicit states. Only visible processors participate. Other branches may still carry sound. Use channel mute for microphone privacy. |
| Rename | Press F2 on a single card or use its context menu. Enter commits, Esc cancels and a blank name restores the original. Aliases only affect local canvas titles. Aliases, colors, shapes and group edits support undo and redo. |
| Reuse and undo | Ctrl+C copies effects and notes across sends and buses. Right-click the target to paste or use Ctrl+V on the current path. Copies keep internal links, aliases, sizes and styles. They omit devices, recording and external connections. Ctrl+Shift+V previews unchanged original inputs only for a single path pasted back to its origin. Deletion bridges only unambiguous linear runs. With canvas focus Ctrl+Z undoes graph edits, Ctrl+Y or Ctrl+Shift+Z redoes them. F8 still stops the mix. |
| Select or pan | Press **H** for Hand and drag anywhere, even over a slider or a cable on a fitted board. Press **V** to select and edit again. The tool menu also accepts arrows, Enter and Esc. Hand preserves your selection, wheel settings and audio. In Drag mode Ctrl-drag still draws a selection box. |
| Settings | Drag mode pans on a background drag and zooms with the wheel. Standard mode selects on drag and pans with the wheel. Ctrl+wheel zooms. Guides snap aligned edges or centers within six screen pixels. Toggle guides in Settings or hold Shift to use the card grid. |
| Selection toolbar | Press Alt+F10 with a selection, then use the arrow keys to reach the alignment, size and appearance tools. Drag after distributing cards to see equal-gap guides. Hold Shift for the grid. |
| Navigate | In Drag mode drag the background, middle-drag or Space-drag to pan. Wheel, Alt with equals or minus, and Ctrl+Shift vertical drag zoom. Period or F frames the selection, or the whole graph when nothing is selected. The selection toolbar offers the same action. Drag, scroll or press Esc to stop the transition. Reduced motion makes it immediate. The Fit button fits the workspace and 0 resets scale. On an overflowing canvas, click, drag or scroll the minimap. Alt+Shift+M toggles it. Jump between mixer and graph in either direction. |

Wheel zoom holds the point under the pointer. Changing scale or opening channel details preserves the layout. Dragging a card or an effect wire near an edge scrolls the view where space permits. Ctrl+Z and Ctrl+Y inside the canvas undo and redo card moves, sizing and arrangement. Card dimensions live in the local layout and stay out of the audio plan.

See the [gesture checklist](canvas-verification.md). Pinning a group or moving a bend changes only the layout. Reconnecting a cable changes the mix. Channel mute and recording remain separate controls.

Right-click an input and choose **[Preview sends](listener-submix.md#preview-sends-from-one-input)**. Check outputs to compare the current and proposed routes without making a patch. Space toggles the focused checkbox. Esc discards the preview.

With the canvas focused, Ctrl+Z also undoes a direct send changed by dragging a patch jack or choosing **Disconnect send**. A microphone muted after the cable edit stays muted. Use the mixer undo button for a send changed with the toolbar or matrix.

### Send one effect output to two destinations

Drag an effect output on a send to another output card, or click the port and then that card. Both destinations follow the same upstream controls. Each retains its own send gain and output mute. This replaces the same input's dry route at the destination. Other inputs stay connected. Existing insert cards remain on the canvas with their terminal cable replaced. Right-click the branch to restore the direct input. Removing or rebinding its upstream processor closes a lost feed.

Each device runs the processing on its own clock and consumes its own processor and delay budget. Devices can have different playback latencies. Scenes retain branches. Keep separate copies for versions predating linked sends.

### Match Windows device names

A1 and B2 identify mixer slots. Choose a Windows playback endpoint for output. Expand **Compare microphone names in other apps** to check the local capture names. For a virtual cable, compare both ends. For Voicemeeter, route its input to a bus inside that mixer and choose the corresponding capture endpoint in the call. Labels alone cannot assign devices or confirm delivery.

Changing channel counts or inserting effects keeps existing positions and the current view. Use Arrange to recompute automatic positions.

Bus effects follow summation and precede the final limiter. Each input port accepts one cable. Outputs may branch. Feedback is rejected. A disconnected input contributes silence. On newly edited paths, a blocked output remains silent even during a chain bypass. Older explicit dry comparisons keep their original behavior. Keep a copy of old scenes for downgrade.

Each path supports 16 processors and 12 notes. A mix supports 16 processing paths and 64 processors. Frame layout and manual positions stay local. Save the scene to keep effects, notes and wiring. Interview and Silent test discard temporary sound settings on stop.

## Earlier editor reference

The instructions and screenshots below use 0.8–0.10 control names. On the unified canvas right-click an output to add a WAV tap and use its WAV mark for transport. Right-click a wire or channel to apply a preset after checking its target. Recording, device and mute protections still apply.

## 0.8 · Shape and monitor sound

Start from one of eleven effect templates. In the six-band EQ, select a band and drag horizontally for frequency or vertically for gain. Enter Q separately. The response plot models the EQ stages in series. Parallel room reverb sends the direct signal to A. Adjust the return on B. The XY pad controls size and damping independently of the wet level. Copy and paste work within one editing session. The footer shows the post-limiter peak of the entire destination bus.

- Basic processing includes gain, pan, width, mono, swap, invert, A/B mix and soft clipping.
- Filters and dynamics include high-pass, low-pass, parametric EQ, low and high shelves, gate, compressor, peak limiter, de-esser and three-band noise reduction.
- Time and modulation include delay, reverb, chorus, flanger, phaser and tremolo. Up to eight nodes can use delay buffers across the mix. Muting and patching clear affected sample history and can cut a shared reverb tail short.

## XML effects

In source builds after 0.10, [Import XML](desktop.md#compatibility) creates an editable graph for each enabled send with supported settings. A muted route still gets its graph. An input with no enabled sends appears in the review only. New sends created later start without those inserts. Copy the chain to a new send deliberately. Local notes preserve source numbers and never enter the DSP plan.

- **Voice color XY** uses the [physical color axes](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=67). X tilts the lows and highs by up to 6 dB. Y adds up to 6 dB of brightness. The independent processor has two fixed splits at 200 and 3,200 Hz and adds no echo. Drag the crosshair or use the arrow keys.
- **Noise reduction** maps the 0–10 amount to a 0–36 dB attenuation range at a starting threshold of −45 dB. Studio estimates noise in memory. Its algorithm and learning behavior differ from Potato. Compression uses the exported threshold, ratio, attack, release and gain when available. Auto makeup and the gate sidechain frequency remain for review. A detailed gate moves to the send when the timings fit. Its detector then sees the fader levels. Basic exports and wide gate timings keep the strip processor.
- **EQ and space** use the active bank and stereo controls. Three-band EQ uses shelves at 120 Hz and 8 kHz with a bell at 1 kHz. A positive wet return mixes into the existing route after the fader and mute. Send and return amounts each scale from 0 to 10. Studio estimates room size from decay and uses its own damping. The first enabled delay tap supplies the time. Additional taps, pre-fader behavior, proprietary room responses and C5 require review.
- **Limits** apply to all imported chains together. If the graphs exceed a per-graph or mix budget, no partial set is installed. The preview explains when only basic channel controls can be imported. The effects-only option is unavailable for that file.

## 0.9 · Record a bus

1. Choose **Interview → FX canvas**. Select the **A2 · To OBS** bus, then click **Recorder**. Move the card anywhere. Its tap is fixed after the final limiter and is available on buses only.
2. With permission to record, choose **Start recording** and confirm a new WAV file in the foreground Windows dialog. Interview records synthetic signals only. For a real mix, first review assignments and start the mixer. The file captures Studio output and cannot verify delivery to another application.
3. Use **Stop recording** to keep mixing. The canvas footer, mixer and tray can stop a take. F8 also stops the mix. Wait for **Saved** before quitting. Finalization blocks the next run. Slow storage may delay shutdown. If a take fails, check the message and file.

![Output recorder and elapsed time in a simulated rehearsal](images/recording-en.png)

One 48 kHz, 24-bit stereo PCM take uses about 1.04 GB per hour and stops near 4 GiB. Use a fresh local name. Network destinations, directory links and overwrites are rejected. A sync client can upload files in its own folders. Choose a local folder outside sync. There is no pre-roll. Scenes persist the node only. File paths and recording state stay out of scenes. Phone, macro and pad controls cannot start recording. Authorized changes to the mix can affect what gets recorded.

## Live echo and short convolution

The 0.10 preview adds two optional effects to the existing 24. Choose a single send to color one source, or a bus to process its entire mix. Select a cable, search the effects library and add a node. The signal follows the current mute and gain. Send inserts run before output alignment, bus inserts after summing and before the final safety limiter. Post-limiter recording includes the active effects.

- **Two-tap echo** returns one echo on the same side and the other on the opposite side. Drag the XY pad or set the two times independently from 20 to 500 ms. The defaults are 120 and 210 ms. Each feedback control spans 0–45%. Zero keeps the first reflection only. The two returns are trimmed to −9 and −15 dB.
- **Short convolution** uses a fixed synthetic stereo room at 48 kHz. Its 64 reflections start at sample 1,423 and end at sample 4,095. It accepts no external files. It adds no lookahead to the dry signal.

Start with the default wet mix of 20% or 18%, respectively. At 100% only the return remains, which is useful on a parallel branch. At 0% the canvas removes that operation from the audio program while keeping the editable settings. An unplugged input stays silent. Use bypass or undo to compare, and save the scene outside rehearsal to keep the changes. Existing scenes do not gain new effects. Direct calls to the native engine also treat a zero-wet delay, reverb, chorus, flanger, phaser, two-tap echo or short convolution as a local bypass boundary: only that node's state and history clear once in constant time, normal dry samples stay bit-exact, nonzero wet edits remain continuous and other routes are untouched.

Each node counts toward the shared limit of eight history buffers, including bypassed edits. Later inserts keep their state when an unrelated rack is renumbered. A hard mute, discontinuity or port replacement clears affected history. A bus shared by several sources may lose the end of its reverb when one contributor is muted. The separate Interview comparison remains a private calculation. It never applies listener settings to a running mix.

The [sample tests](../tests/desktop/effects_tests.cpp) cover stereo impulses, feedback, irregular block sizes, history wrap, mute, replacement and zero-wet bypass boundaries. Run `fw_effects_bench --space` for the device-free 8 × 8 comparison. The zero-wet case sends both nodes directly to the native engine to measure its defensive bypass. A canvas with both amounts at zero emits neither node.

## Further design

See the [sound and routing roadmap](sound-and-routing.md) for priorities after 0.9, candidate processors and acceptance tests. The effects library table below groups earlier design ideas by function. Some of them shipped in 0.8 and 0.9.

The proposals below include future capabilities such as network microphones, shared auxiliary returns, multitrack capture, latency compensation and external hardware. See the three sections above and the import compatibility table for current behavior.

## Build an interview mix

Select a cable, search for an effect and insert it. Drag a second effect ahead of the first to compare the order. Split a signal to create a parallel path. Combine paths at a mixer with a gain and mute for each input.

```text
Host mic → Gate → EQ → Compressor → Host strip ────────┐
                                     └─ Send → Reverb ─┤
Guest mic → High-pass → Guest strip ───────────────────┤
Player → Music strip ──────────────────────────────────┤
                                                       ↓
                                                Program mixer
                                                       ↓
                                            Bus EQ → Output limiter
                                                       ↓
                                                Program output ──→ OBS endpoint
                                                       └─ Tap ───→ Recorder
```

**Program output** is the final digital signal inside Studio. Its tap copies the same muted and limited samples before the device. Recording needs no loopback and consumes no extra playback bus. A separate guest return excludes the guest’s dry signal **and every effect containing it**. A shared reverb containing the guest must be excluded or rebuilt from the remaining inputs. Check the result at the receiver.

Keep the existing mixer, matrix and canvas on one model. Make each strip and bus a stable node with expandable effects. A matrix cell controls its direct send. Show indirect paths as inspectable summaries. Removing a direct cable must leave other branches visible. Moving a node, bending a cable or editing a plain-text sticky note changes layout only. Offer searchable insertion, keyboard reordering, undo and a preview of affected outputs before applying a change.

## What to reuse from ComfyUI

These are fixed source revisions reviewed for design. The [group geometry](../third_party/litegraph/groups.js) and [topological sort and arrangement routines](../third_party/litegraph/order.js) adapt the MIT-licensed LiteGraph subtree in the ComfyUI frontend. See [notices](../THIRD_PARTY_NOTICES.md#litegraph-in-comfyui).

| Source | Candidate for FaderWeave |
| --- | --- |
| ComfyUI core · [cycle diagnostics](https://github.com/Comfy-Org/ComfyUI/blob/b893c8950700d42762c6ce08dbd7acf659a384be/execution.py#L960-L982), [type checks](https://github.com/Comfy-Org/ComfyUI/blob/b893c8950700d42762c6ce08dbd7acf659a384be/execution.py#L1056-L1074), [output discovery](https://github.com/Comfy-Org/ComfyUI/blob/b893c8950700d42762c6ce08dbd7acf659a384be/execution.py#L1293-L1304) | Report the exact failing cable and cycle. Walk backward from active outputs and meters to identify required processing. Keep batch execution and result caching out of the audio callback. |
| ComfyUI frontend · [virtual notes](https://github.com/Comfy-Org/ComfyUI_frontend/blob/d78282455512ed8331c5101c9c2a5bda05366f83/src/extensions/core/noteNode.ts#L12-L38), [reroutes](https://github.com/Comfy-Org/ComfyUI_frontend/blob/d78282455512ed8331c5101c9c2a5bda05366f83/src/lib/litegraph/src/LGraph.ts#L1912-L1944), [workflow serialization](https://github.com/Comfy-Org/ComfyUI_frontend/blob/d78282455512ed8331c5101c9c2a5bda05366f83/src/lib/litegraph/src/LGraph.ts#L2821-L2843) | Persist annotations and cable geometry in the scene. Strip them from executable plans. Preserve node identity through save, undo and reload. |
| Original LiteGraph · [typed outputs](https://github.com/jagenjo/litegraph.js/blob/422723baa74e6423fcb4a893ce60931edcad116a/src/litegraph.js#L3477-L3488), [inputs](https://github.com/jagenjo/litegraph.js/blob/422723baa74e6423fcb4a893ce60931edcad116a/src/litegraph.js#L3567-L3580), [connection checks](https://github.com/jagenjo/litegraph.js/blob/422723baa74e6423fcb4a893ce60931edcad116a/src/litegraph.js#L4382-L4398) | First candidate for a small source adaptation. Test its one-input, many-output link model against Studio’s existing patch gestures. Require explicit mixer inputs for summing and separate audio, sidechain and meter ports. |

The [core license](https://github.com/Comfy-Org/ComfyUI/blob/b893c8950700d42762c6ce08dbd7acf659a384be/LICENSE#L1-L4) is GPL v3. The [frontend package](https://github.com/Comfy-Org/ComfyUI_frontend/blob/d78282455512ed8331c5101c9c2a5bda05366f83/package.json#L1-L8) declares GPL-3.0-only. Its [LiteGraph subtree](https://github.com/Comfy-Org/ComfyUI_frontend/blob/d78282455512ed8331c5101c9c2a5bda05366f83/src/lib/litegraph/LICENSE#L1-L19) carries an MIT notice, as does [original LiteGraph](https://github.com/jagenjo/litegraph.js/blob/422723baa74e6423fcb4a893ce60931edcad116a/LICENSE#L1-L19). Check provenance per file before adapting anything. Pin the revision and paths, retain notices, document dated changes and follow the [distribution checklist](../THIRD_PARTY_NOTICES.md#future-imports-and-distribution). Keep Studio’s own modules under AGPL-3.0-only.

## Effects library

The [Potato manual](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf) and [Remote API](https://download.vb-audio.com/Download_CABLE/VoicemeeterRemoteAPI.pdf) document familiar controls. A read-only static check of Potato 3.1.2.2 also found labels such as `StripComp`, `StripGate`, `BusMode` and `RecordMode`. Names help identify controls. They cannot establish DSP algorithms, exact sound or safe parameter conversions. Preserve the [current XML compatibility limits](desktop.md#compatibility) until each mapping has tests.

| Stage | Nodes and behavior |
| --- | --- |
| 1 · Basic chain | Expose existing high-pass, gate, linked compressor, mono, trim, pan, meter and output safety limiter. Add an explicit mixer and a stereo output with mute and channel swap. Preserve old scene sound and existing macro targets. |
| 2 · Voice | Expand [compressor and gate controls](https://download.vb-audio.com/Download_CABLE/VoicemeeterRemoteAPI.pdf#page=12) with threshold, timing, ratio and knee for compression, hold and attenuation for gating. Treat [noise reduction](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=23) as a separate optional processor with learn, strength and bypass. Keep learned profiles in memory. |
| 2 · Tone | Offer an [INTELLIPAN-inspired XY pad](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=19) for tone, stereo placement or modulation, with numeric controls and reset. Add [parametric EQ](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=29) on strips and buses with six cells, filter type, frequency, gain, Q and A/B comparison. |
| 3 · Parallel effects | Add pre/post-fader sends, [stereo reverb and multi-tap delay](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=35) with wet-only returns and independent bus levels. Keep pre-fader sends behind mute. Bound delay feedback inside the effect. |
| 4 · Record | Begin with a stereo program tap. Add synchronized individual strip taps after verifying mute, alignment and storage failure handling. |
| Later · Hardware and formats | Model [external FX1/FX2](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=39) as reviewed send/return endpoint pairs. Potato’s external routing uses ASIO. Studio currently uses WASAPI. Defer [multichannel bus modes](https://download.vb-audio.com/Download_CABLE/VoicemeeterRemoteAPI.pdf#page=14) including composite, upmix and channel extraction until channel layouts and conversion rules are explicit. |

## Runtime and recording rules

- **Compile before applying.** Store versioned nodes, typed ports, cables and layout separately from live bindings. Validate known types, finite ranges, channel counts and memory and latency budgets. Reject cycles, including sidechains and known device loops. External acoustic paths need manual review. An invalid edit leaves the previous plan running. Scene recall stays stopped.
- **Respect the clocks.** Build a topological plan and allocate buffers off the audio thread. Process a shared branch once per clock domain. Use bounded queues and drift correction across independent devices. Align parallel branches by declared latency. Swap plans at a block boundary and retire old state off-thread. Keep locks, allocation, file I/O and UI traffic out of rendering.
- **Bypass and mute differ.** Bypass an insert by crossfading to latency-matched dry audio. Bypassing an auxiliary return should silence the wet path. Mute cuts every affected send and recording tap, including pre-fader sends. Clear buffered contributions and effect tails before reopening. Reset an entire shared return if the muted source cannot be removed independently. Samples already delivered downstream remain outside Studio’s control.
- **Recording needs a local action.** [Potato’s pre-fader recording option](https://vb-audio.com/Voicemeeter/VoicemeeterPotato_UserManual.pdf#page=42) can ignore mute. Studio’s proposed taps always honor source and selected bus mutes. Require consent, a local destination, explicit track arming and a separate start. Show active tracks, elapsed time and stop while minimized. Never restore arming, file paths or recording from a scene, macro, remote command or reconnect.
- **Protect playback.** Send time-stamped samples to a bounded writer queue. On overflow, disk failure or device change, stop recording, flag the incomplete take and finalize recoverable data. Keep unaffected playback running. No pre-roll or silent overwrite.

## Acceptance before real recordings

1. In the [virtual test harness](virtual-testing.md), compare legacy scenes to the fixed mixer. Verify insert, reorder, bypass, undo and note round trips. Reject mismatched ports, loops and excessive plans without changing sound.
2. Feed impulses and distinct synthetic tones through dry and wet branches. Check delay alignment, limiter ceiling, mute during a long tail, rapid reopen and guest isolation at every return and tap.
3. Use a memory writer and simulated slow disk, full disk and disconnects. Verify equal track lengths, visible failure, no audio-thread stalls and zero recording after recall. Measure worst block time, queue depth and resyncs against the same fixed-chain workload.
4. Only after these checks, use a disposable setup with explicit permission. Validate the destination, external loop latency, receiver mute and recorded files separately. Keep personal audio, presets and screenshots out of public fixtures.
