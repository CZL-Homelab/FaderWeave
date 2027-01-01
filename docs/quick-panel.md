# Build your own quick panel

[简体中文](quick-panel.zh-CN.md) · [Current control pad](desktop.md#control-pad) · [Multi-device roadmap](multi-device.md) · [Sound and routing](sound-and-routing.md)

**The Windows 0.10 preview supports two control pads at once.** Linux and macOS retain one regular pad. Try **Interview** for a silent rehearsal or open **Control pad** during a running mix.

1. Select **Panel → Meeting → Edit**. Pick the host mic under **Node**, choose **Mute** under **Field**, press **+**, then **Done**. To add several mutes, star channels under Inputs or Outputs and choose **Starred mutes** in the editor.
2. On Windows, use **Compact** to put the tools away and the pin to keep the pad on top. Press the pin again to unpin. **Expand** returns to the previous size. Use **Show control pad** in the tray to find it again. Closing the pad keeps mixing. A newly opened window starts unpinned.
3. Edit again to add gain and an output peak. Gain changes in 1 dB steps. Input peaks are pre-mute. **Peak** shows the higher channel peak. **Stereo** shows L and R separately in dBFS. Expired readings show **No data**. The **Gain reduction** card reads the channel compressor's actual reduction in dB and shows **No data** while that compressor is off, reset or unavailable. Check delivery separately at the receiver.
4. **Meeting**, **Game** and **Stream** each hold up to eight cards. Choose **List**, **Row** or **Grid**. Scroll sideways when a row is too wide. The window remembers each layout’s scroll position for this run. Drag the numbered label or use the arrows to reorder. Select **View only** to prevent edits on a card. Only mute and gain can be writable. Undo keeps up to 12 layout changes. Cancel discards the draft. Remove all cards and choose **Done** to clear a layout. Switching layouts and undoing layout edits leave the mix alone.

You can also select a running input or output in Studio and choose **Add to panel** in its inspector. Pad 1 preselects that node. Press **+** to add a card. An existing draft or lock stays in place. Select **input → output** under **Node** to inspect a send or its effects. Choose **Studio · Status** for recording, shortcuts and engine load.

## Using two pads

1. On Windows choose **Open pad 2** at the bottom of the regular pad. Finish or cancel a draft first and expand a compact pad. Repeating the command brings back the same window. Studio offers separate tray commands for both pads.
2. Pad 2 starts on **Panel → Meeting**. Lock a meeting mute on pad 1 and use **Stream** on pad 2 to watch programme levels. Each pad owns three layouts and displays up to eight cards. Editing, locking, pinning, compact mode and closing are independent. Both pads operate the same mix. A mute made from one is visible on the other. Locking one window only restricts that window.
3. In **Edit** choose **Small**, **Standard** or **Large** per card. Optional short names allow up to 12 letters, digits, spaces, dots, hyphens or underscores. A short name changes only the caption. The channel code or parameter remains visible. Rebinding clears the old alias and keeps the size. Both pads share a pad theme preference.
4. Studio remembers separate normal and compact bounds for each pad until Studio exits. Reopening returns to the normal size and layer. Both pads keep their saved layouts across launches. Studio starts without opening or pinning a pad.

Studio keeps layouts locally and indicates when storage fails. Stopping clears Favorites and keeps saved layouts. Studio checks channel and device identity again each time. When a card says **Channel binding expired**, choose **Edit** to select the current channel or remove the card. Rebind application audio on each new run. Rehearsal bindings never substitute for a real device.

![Concept with synthetic data. The picker adds a mic mute button, game gain and a program meter to a pinned window.](images/quick-panel-en.png)

*This concept illustrates future options. Start from a channel inspector in Studio or the pad editor.*

## Changing a device during a mix

While Windows switches a device or reports it offline, both pads show **Waiting for device** on affected processor cards. A send depends on its input and output. A bus depends on its output. Locate and new processor bindings pause on those paths. You can still mute the affected channel, and unrelated controls keep working.

If the switch fails or the same device reconnects, Studio rechecks the original cards when the device is ready. Switching to a different device expires the affected channel, send and processor cards in every layout for this run, even if you switch back. Choose **Edit** to bind them again. The regular Inputs and Outputs views still control the current channels. At the next start, Studio checks saved channel and send assignments again.

## Watch one processor setting

Choose **Silent test → FX canvas**. Pick an assigned send or bus, apply **EQ · Six bands** and select the third band. Choose **Add to panel**. On the pad, choose the frequency field and press **+**. Do the same for gain and choose **Done**. In the panel editor, try `A1 n3 EQ` to search by bus, node number and type. Labels and units come from the [effect definitions](../packages/routes/workflow.mjs).

Choose **Locate** on a card to open the original send or bus in Studio, select the processor and highlight the parameter. Focus lands on the parameter group so arrow keys do not turn a knob on arrival. Finish any pending connection, drag, typed edit or other open dialog first. A locked pad blocks navigation and layout changes.

- Cards show committed settings and distinguish node mute, processor bypass and rack bypass. Muting a processor silences its branch. Other parallel branches can still pass audio. Use **Locate** to review or unmute the node in Studio. Use the channel mute control to silence an entire input.
- An **Output blocked** status means that rack bypass cannot pass dry audio because the graph has no usable path. Check muted nodes, disconnected cables and mixer inputs. Settings cannot confirm audio delivery; live gain reduction comes from the channel compressor's Gain reduction card and from each canvas compressor card, which shows No data while its node is bypassed, muted or not yet processed. Notes, recording taps and processors without parameters stay out of the parameter picker.
- During a run, moving or reordering a processor, adjusting it, muting it, bypassing it or reopening the pad preserves its identity. Recreating a node, reapplying a preset or pasting a rack creates fresh instances, even with identical numbers and values. Undo can restore the original processor.
- Replacing an endpoint, recalling a scene, restarting a rehearsal or relaunching Studio leaves an **Original node unavailable** placeholder without a Locate button. Choose **Edit** to rebind that card to a processor of the same type or remove it. Other cards stay unchanged. The live identity stays in memory. The saved placeholder retains only type, location hints and parameter position.
- Only the editor receives the list of available processors. The running panel gets selected settings and their mute, bypass and blocked states. A settings-only layout requests no levels or engine timing. These cards are read-only and share the eight-card limit.

## Current controls and design ideas

1. **Add.** Choose a control from the channel inspector, FX canvas or pad editor. Status bar shortcuts and arbitrary node summaries remain ideas for later. As in [Q-SYS user control interfaces](https://help.qsys.com/q-sys_9.3/Content/Schematic_Library/user_control_interface.htm), reference the same underlying control. Removing a widget leaves its node intact.
2. **Arrange.** Following [TouchOSC's editor and control surface modes](https://hexler.net/touchosc/manual/editor-interface), suspend audio edits from the panel while arranging it. Search, drag, reorder with arrows or undo. Set card sizes and short names. Separate layout preview remains a design idea. Choose a single row, column or grid. Mark individual items read-only. The main mixer and enabled mute shortcuts still work during layout edits.
3. **Use.** Choose **Done** to hide editing tools. The smallest layout keeps one item and an accessible window handle. Show mute with an icon and text. Display values confirmed by the mixer. Undoing a layout edit must preserve a later mute.
4. **Save.** Start from Favorites or customize the local Meeting, Game and Stream layouts. Switching layouts changes only the visible items and their placement. Leave the scene, processing and recording state alone. Deleting a layout preserves the mix.

| Example layout | What to keep | Where to put it |
| --- | --- | --- |
| Meeting | Mic mute, call bus level, engine status | A normal window beside the meeting, collapsible to just mute |
| Game | Mic mute, game gain, stereo program meter | Pinned at the screen edge, controls locked, enabled global shortcuts still available |
| Stream | Mic mute, music gain, program level, recording duration | Column on a second display, frequent controls first, read-only recording status |

The panel follows Studio’s [theme](themes.md) by default. Give the panel its own high-contrast look or switch back to following Studio. Either choice preserves the layout, pin and lock.

## Pinning, locking and click-through

| Choice | Behavior and way back |
| --- | --- |
| Normal window (initial default) | Move, resize or let another window cover it. Minimize Studio and leave the panel visible. Close only the panel to keep mixing. Exiting Studio closes all windows. |
| Pin on top (Windows) | Press the pin again to return to normal. Use a border, pin state and text. Raise only that panel. Leave the main window unchanged. See [PowerToys](https://learn.microsoft.com/en-ie/windows/powertoys/always-on-top) and [OBS projector settings](https://obsproject.com/kb/power-of-projectors). |
| Lock controls | Available in either layer. Meters keep updating. Prevent sound changes from the panel while keeping unlock and local emergency stop available. A locked window still receives pointer events. |
| Read-only click-through (unavailable) | Inspired by [Xbox Game Bar](https://learn.microsoft.com/en-us/xbox/game-bar/guide/click-through). Tray recovery depends on a functioning Windows shell. A locked pad still receives pointer input. First verify that a tray command can bring back the panel, unlock it and restore interaction. Reset click-through on restart. |

Refreshing, restoring a layout or changing the window layer must never request keyboard focus. Clicking a control can still take focus from a game. Test desktop and borderless windows first. Exclusive full screen and the secure desktop are outside the target. For continuous game focus use an enabled shortcut or [phone control](remote.md).

## Start with the existing control pad

[Today's pad](../apps/studio/deck.mjs) stars whole channels and clears Favorites when the mix stops. It already offers a control lock, mute, 1 dB gain steps and peaks. Input meters are pre-mute and may move while muted. The panel can place mute, stereo levels and clip risk on separate cards for the same channel.

| Order | Scope and acceptance |
| --- | --- |
| 1 · One small window, 0.10 | The [Windows pad](../apps/windows/pad.cpp) supports pinning, compact mode and tray recovery. Compact mode starts with a 300 × 185 client area and a minimum of 230 × 144 logical pixels. Each mode keeps its own size and location for the lifetime of Studio. [Studio](../apps/studio/control.mjs) checks lock, permissions and request freshness. |
| 2 · Nodes and status, 0.10 | The [field list](../apps/studio/panel-fields.mjs) limits node types, units, ranges, writes and meter demand. Channels, sends, rack summaries, read-only processor settings, navigation and Studio status are available. The picker excludes subgraphs, notes and unknown nodes. |
| 3 · Multiple displays and extensions | Windows supports two pads with independent position, size and layout. All hosts support card names and sizes. Edge snapping, pointer pass-through, effect writes and phone layout sync remain outside this implementation. |

### Implementation and safeguards

- **Window.** Use [SetWindowPos](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwindowpos) with `HWND_TOPMOST` or `HWND_NOTOPMOST` and `SWP_NOACTIVATE`. Keep passive refresh separate from foreground activation. Save positions relative to the [monitor work area](https://learn.microsoft.com/en-us/windows/win32/gdi/positioning-objects-on-multiple-display-monitors). Handle [DPI changes](https://learn.microsoft.com/en-gb/windows/win32/hidpi/wm-dpichanged) and bring the panel back on screen if a display disappears.
- **Binding.** The [local store](../apps/studio/panel-layout.mjs) keeps a channel, role, device fingerprint or rehearsal reference, field, read-only flag, optional short name, size and layout order. Process IDs stay in memory. Studio revalidates the mix and device identity. Explain expired bindings and disable writes and navigation on duplicate aliases, replacement, deletion or session loss. Layouts carry no permissions, scripts, recording paths or audio. Never replay a gesture in a new run.
- **Access.** Initially allow only mute and gain on assigned channels of a running mix. Other values default to read-only. Keep starting a recording, choosing devices, rewiring and starting the engine in Studio. Hydra stays read-only. The local panel opens no network listener. Label pre-mute input level, output level and channel mute separately. Check delivery at the receiver.
- **Cost.** Each open pad owns one WebView and releases it on close. Both use the [desktop host's](../apps/windows/main.cpp) single polling clock and shared audio stream. Windows, Linux and macOS use [shared subscription rules](../apps/native/panel_meters.hpp). When Studio is hidden, one or both visible pads requesting meters raise steady-state polling from 4 to 8 Hz. Windows phone demand remains independent. Startup, shutdown and shortcut confirmations retain their faster deadlines. Only peak, stereo, clip risk and load require meters. Editing releases those subscriptions. Coalesce repeated readings and send state changes separately. Stop meter painting when hidden or minimized. Evaluate idle view reclamation using [WebView2 guidance](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/performance).

## Stage 2 acceptance

Each pad’s three local layouts keep the eight-card limit. Studio rechecks permissions and bindings for mute and gain on every operation.

| Item | Required behavior | Current result and remaining work |
| --- | --- | --- |
| Nodes | Open from the inspector or pad. Check both ends of a send. Layout edits leave the mix untouched. | Paths count open and enabled sends using shared gate rules. Send state, gain, rack bypass and processor counts are visible. |
| Processor settings | Follow the original through reordering. Do not reassign by number after deletion, paste or scene recall. | Six-band EQ, parameter changes, individual rebinding and undo/redo pass. Gain reduction now reads the channel compressor's actual value, and each canvas compressor card reads its node's actual reduction; other live DSP readings remain open. |
| Locate | Accept only saved cards in the active window and layout. Reject wrong fields, expired requests and previous windows. | Cross-graph selection, reused numbers, control lock, pending input, reopening and replay checks pass. Navigation sends no audio commands. |
| Layouts | Save all three independently. Preserve row scroll position across switches. Undo both drag and arrow moves. | Narrow scrolling, lock and restoration checks pass. Locate keeps a 44 × 44 target at the smallest compact size of 230 × 144. |
| Stereo | Label pre-mute and output readings and display independent L and R values. Clear stale data. | Native stereo pairs are available. A missing side invalidates the pair. After 1.25 s without a frame, levels, clip risk and load show **No data**. |
| Clip risk | Check linear peaks before dB rounding, distinguish limiting and preserve events between refreshes. | A sample magnitude of at least 1.0 and limiter activity have separate one-second holds. Both can appear together. These flags cannot establish true peak or distortion at the receiver. |
| Recording and shortcuts | Time only the current take. Omit paths, keys, macros and recording commands. | Read-only bus, phase and duration use frames written at 48 kHz. Registration and conflict counts distinguish pending, unassigned and unavailable shortcuts. |
| Engine load | Subscribe only while visible. Stop timing on edit, hide or stop. Never fill missing samples with zero. | Busy wall time divided by observed time includes mixing and servicing I/O and excludes the explicit worker wait. This measures the audio worker only. System CPU requires separate measurement. |
| Performance and isolation | Compare one button, eight cards, hidden and restored views. Keep one meter stream and the existing phone protocol. | Synthetic checks below pass. Physical hardware, process cost and endurance remain open. |

## Stage 3 acceptance

| Item | Checks and results |
| --- | --- |
| Window isolation | Two pads maximum on Windows. The hidden test opens Studio and both pads, checks that resizing and restoring pad 2 leaves pad 1 in place, then mutes another synthetic channel while pad 1 is locked. |
| Display removal | Each pad remembers normal and compact bounds separately. When the saved frame is entirely off all displays, restore the client size and offset relative to the new work area in logical pixels. Edge-aligned pads stay flush and the frame fits inside the work area. Reopening starts at normal size. |
| Identity and permissions | The host identifies the sending WebView. Revisions are unique across pads. Cross-window replay, requests from an earlier window and a replacement effect with the same number are rejected. Captions confer no permissions. |
| Storage | Old layouts still load. The local layout save can use 512 characters. Other pad requests remain capped at 256. All three full layouts fit the 8192-character per-pad limit. Reject an invalid caption, size or duplicate binding as a unit. |
| Demand | Two load cards start timing once. The last consumer leaving stops it. Ten simulated seconds produced 84 changing foreground frames per pad. With Studio in the background and one pad hidden the counts were 0 and 80. Both hidden received zero. |
| Pointer pass-through | No switch is exposed. Test a permanent recovery path, shell restart and a safe default on relaunch on an isolated desktop before enabling it. |

Run `node --test tests/panel-windows.test.mjs tests/panel-layout.test.mjs` for isolation and persistence. Run `npm run test:studio -- --panel-pair --pair-bench --images` for two pads, lock, rebinding, narrow layout and click timing. Use `--panel-bench` alone for one pad.

The [offline placement test](../tests/desktop/pad_placement_tests.cpp) uses synthetic frame insets. On a 144 DPI left display starting at (−1920, 0), a compact 320 × 200 client at logical offset (24, 32) spans (−1884, 48) to (−1404, 348) in physical pixels. Simulated removal restores (24, 32) to (344, 232) on the 96 DPI primary.

The test covers both pads, both sizes, 16 round trips and 25 source/destination pairs from 100% to 200%. Caption and border rounding are handled separately from the client area. A temporary frame clipped before the DPI update cannot replace the saved offset. A manual move takes priority. The [replay commands](verification.md#offline-windows-pad-geometry) create no windows. Real hot-plug, scaling, focus and tray recovery still need an isolated desktop.

Three alternating headless runs compared with `1fed78a`, with 20 mute confirmations per run. Times are milliseconds.

| Scenario | P95 run 1 | P95 run 2 | P95 run 3 |
| --- | ---: | ---: | ---: |
| Previous single pad | 11.0 | 11.0 | 11.0 |
| Current single pad | 15.1 | 11.0 | 10.9 |
| Two pads, first locked, second in use | 14.2 | 11.0 | 11.1 |

The two-pad case also shows load. Single-pad meter counts and bytes matched the previous build. Times end at the first confirmed frame. Process costs, audio latency, sustained dropouts and multi-display focus still require isolated checks.

## Platform coverage

| Platform | Verified | Requires hands-on checks |
| --- | --- | --- |
| Windows | Hidden Studio and its two WebView2 pads add an EQ parameter on a synthetic bus and locate band 3 gain on A1. The self-test suppresses foreground activation. | Restoring from minimized, focus, pinning, mixed scaling, monitor removal and tray recovery. |
| Linux | A simulated host checks the send, processor, parameter and request to return to Studio. The Qt window entry point is wired. | Native Qt build, foreground activation and window manager behavior. |
| macOS | A simulated host checks the same interaction and the main window entry point is wired. | Native WKWebView build, occlusion and focus across Spaces. |

Linux and macOS support one ordinary pad. Pinning, compact mode and tray recovery for the pad are Windows features. Passive updates never request foreground activation.

## Verification

Run `npm run test:studio -- --panel-only` for card selection, reordering, lock, saved layouts, recovery from minimization and sizing in both languages. Use `--panel-nodes` for just the inspector entry, eight status cards, recording, expiry and recovery. Use `--panel-fx` for the canvas and rebinding or `--panel-hosts` for simulated Linux and macOS subscriptions, recovery and shortcut availability. Replace `--panel-only` with `--panel-bench` to measure the 95th percentile over 20 mute clicks to the first frame with confirmation. The headless test uses synthetic data and simulates window commands. Check real window behavior separately.

- **Synthetic mix.** Run the [control](../tests/control.test.mjs) and [panel](../tests/panel-control.test.mjs) tests. Race a panel edit against Studio and a simulated shortcut. Mute only the selected mic while other sources keep their routes. Reject duplicate, timed-out and stale requests. Disable on stop, mark expired meters **No data** and wait for a fresh snapshot on return.
- **Window and input.** On isolated Windows, use an ordinary test window to check occlusion, pin and unpin, focus, tray recovery and minimized Studio. Test 100%, 150% and 200% scaling and display removal. Cover both languages, keyboard operation, [alternatives to dragging](https://www.w3.org/WAI/WCAG22/Understanding/dragging-movements.html), visible focus, reduced motion and [44 × 44 CSS pixel touch targets](https://www.w3.org/WAI/WCAG22/Understanding/target-size-enhanced.html).
- **Performance targets.** Hold the synthetic mix constant across tray alone, today's pad, one button, eight widgets and fully hidden panels. Log process-tree CPU, memory, messages per second and dropouts. Compare equivalent visible fields with the existing pad. Target zero additional audio streams, no new dropouts and zero meter paints per second for a hidden panel. Measure action to confirmed display separately with an initial P95 target of ≤ 200 ms.

**Single-window baseline.** Run `node --test tests/panel-control.test.mjs` to repeat the ten-second simulated meter budget. Compared with `1d68ab4`, the existing pad and eight peaks retained their cadence. Eight stereo and eight mixed status cards matched it. Each sent 84 changing or 14 steady updates with 40 ms input frames, and 80 changing updates with Studio in the background and a visible pad receiving 125 ms frames. Tray only, one mute and hidden sent zero. Restoring the pad repeated the same budget. Eight stereo cards used 10,080 bytes of meter JSON for the changing foreground run versus 6,048 for eight peaks.

Three alternating `--panel-bench` runs of 20 mute clicks gave P95 values of 14.4, 11.4 and 14.7 ms at baseline and 11.0, 17.1 and 11.0 ms with the status cards. These timings end at the confirmed frame in headless Chromium. Device latency and dropouts need separate, isolated measurement.

**Processor regression.** Repeating the message checks against `1cc22d5` gave identical foreground, background, steady, hidden and recovery counts for existing layouts. Eight settings selected from 64 processors received zero meter packets over 250 ticks. Changing an unselected setting sent no view update. Alternating three mute timing runs gave P95 values of 11.0, 10.9 and 18.1 ms at baseline and 18.0, 11.0 and 22.0 ms with processor support. This small sample does not establish a speedup. Linux and macOS coverage includes simulated pages and the shared timing policy. Native windows and process costs still need testing on each platform.

**Navigation and layout regression.** Three alternating `--panel-bench` runs of 20 mute clicks gave P95 values of 10.8, 11.0 and 11.0 ms on `50ddba8` and 10.9, 11.1 and 11.7 ms on this build. The ten-second synthetic meter comparisons matched baseline bytes and counts, with 84 changing foreground updates, 14 steady updates and 80 changing updates with Studio in the background and the pad visible. Mute alone, a hidden pad and tray alone each received zero. Locate adds no meter subscription. Search and arrangement edit only the local draft. Device latency, foreground activation, process cost and long-run dropouts remain unmeasured.
