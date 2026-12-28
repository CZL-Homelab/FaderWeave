# Build your own quick panel

[简体中文](quick-panel.zh-CN.md) · [Current control pad](desktop.md#control-pad) · [Multi-device roadmap](multi-device.md) · [Sound and routing](sound-and-routing.md)

**Desktop proposal after 0.9. No release scheduled.** Set up the mix, minimize Studio to the tray and leave just one mic mute button in the corner. Add a gain control for the game and a meter to watch the program for overloads. Each item can come and go independently.

![Concept with synthetic data. The picker adds a mic mute button, game gain and a program meter to a pinned window.](images/quick-panel-en.png)

*The picker is on the left. The small window on the right is pinned in this preview. Put the picker away for everyday use.*

## Pick a single item from any node

1. **Add.** Choose **Add to quick panel** from a mixer strip, routing graph, effect node or status bar. Take the node summary or just one parameter or reading such as compressor gain reduction. As in [Q-SYS user control interfaces](https://help.qsys.com/q-sys_9.3/Content/Schematic_Library/user_control_interface.htm), reference the same underlying control. Removing a widget leaves its node intact.
2. **Arrange.** Following [TouchOSC's editor and control surface modes](https://hexler.net/touchosc/manual/editor-interface), suspend audio edits from the panel while arranging it. Search, preview, drag, reorder with arrows, resize, rename or undo. Choose a single row, column or grid. Mark individual items read-only. The main mixer and enabled mute shortcuts still work during layout edits.
3. **Use.** Choose **Done** to hide editing tools. The smallest layout keeps one item and an accessible window handle. Show mute with an icon and text. Display values confirmed by the mixer. Undoing a layout edit must preserve a later mute.
4. **Save.** Start from Favorites or customize the local Call, Gaming and Stream layouts. Switching layouts changes only the visible items and their placement. Leave the scene, processing and recording state alone. Deleting a layout preserves the mix.

| Example layout | What to keep | Where to put it |
| --- | --- | --- |
| Call | Mic mute, call bus level, engine status | A normal window beside the meeting, collapsible to just mute |
| Gaming | Mic mute, game gain, stereo program meter | Pinned at the screen edge, controls locked, enabled global shortcuts still available |
| Stream | Mic mute, music gain, program level, recording duration | Column on a second display, frequent controls first, read-only recording status |

The panel follows Studio’s [theme](themes.md) by default. Give the panel its own high-contrast look or switch back to following Studio. Either choice preserves the layout, pin and lock.

## Pinning, locking and click-through

| Choice | Behavior and way back |
| --- | --- |
| Normal window (initial default) | Move, resize or let another window cover it. Minimize Studio and leave the panel visible. Close only the panel to keep mixing. Exiting Studio closes all windows. |
| Pin on top | Press the pin again to return to normal. Use a border, pin state and text. Raise only that panel. Leave the main window unchanged. See [PowerToys](https://learn.microsoft.com/en-ie/windows/powertoys/always-on-top) and [OBS projector settings](https://obsproject.com/kb/power-of-projectors). |
| Lock controls | Available in either layer. Meters keep updating. Prevent sound changes from the panel while keeping unlock and local emergency stop available. A locked window still receives pointer events. |
| Read-only click-through (later experiment) | Inspired by [Xbox Game Bar](https://learn.microsoft.com/en-us/xbox/game-bar/guide/click-through). Opt in separately to pass pointer input to the application underneath. First verify that a tray command can bring back the panel, unlock it and restore interaction. Reset click-through on restart. |

Refreshing, restoring a layout or changing the window layer must never request keyboard focus. Clicking a control can still take focus from a game. Test desktop and borderless windows first. Exclusive full screen and the secure desktop are outside the target. For continuous game focus use an enabled shortcut or [phone control](remote.md).

## Start with the existing control pad

[Today's pad](../apps/studio/deck.mjs) stars whole channels and clears Favorites when the mix stops. It already offers a control lock, mute, 1 dB gain steps and peaks. Input meters are pre-mute and may move while muted. The current combined peak cannot represent left and right separately. The stereo display, effects and recording information in the concept are future work.

| Order | Scope and acceptance |
| --- | --- |
| 1 · One small window | Reuse the [Windows pad](../apps/windows/pad.cpp) and [local command checks](../apps/studio/control.mjs). Build individual widgets, saved layouts, normal and pinned states, lock and tray recovery. Revise the current minimum size of 342 × 405 logical pixels. Test a single mute button, then add one gain control and one bus peak. No dependency on new effects or drivers. |
| 2 · Nodes and status | Offer a common picker for inputs, outputs, sends, effects, subgraphs, recorders, notes and other nodes. Declare display fields, units, ranges, access and cadence per type. Add stereo levels, clipping, paths, hotkey conflicts, recording duration and engine load. Mark missing data unavailable. For unknown nodes show only the type and a link back to the node. |
| 3 · Multiple displays and extensions | Allow separate panels with individual positions, dimensions, edge snapping and pin settings. Evaluate read-only click-through and editable effect parameters. Design, validate and test each new write separately. Phone layouts may reuse placement but must rebuild their visible items from device grants. |

### Implementation and safeguards

- **Window.** Use [SetWindowPos](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwindowpos) with `HWND_TOPMOST` or `HWND_NOTOPMOST` and `SWP_NOACTIVATE`. Keep passive refresh separate from foreground activation. Save positions relative to the [monitor work area](https://learn.microsoft.com/en-us/windows/win32/gdi/positioning-objects-on-multiple-display-monitors). Handle [DPI changes](https://learn.microsoft.com/en-gb/windows/win32/hidpi/wm-dpichanged) and bring the panel back on screen if a display disappears.
- **Binding.** Persist source references, field choices, styling and window preferences locally. Studio must revalidate the current mix, node and device identity. Show **Needs binding** and disable writes on ambiguity, replacement, deletion or session loss. A name or slot alone cannot identify a target. Layouts carry no permissions, scripts, recording paths or audio. Never replay a gesture in a new run.
- **Access.** Initially allow only mute and gain on assigned channels of a running mix. Other values default to read-only. Keep starting a recording, choosing devices, rewiring and starting the engine in Studio. Hydra stays read-only. The local panel opens no network listener. Label pre-mute input level, output level and channel mute separately. Check delivery at the receiver.
- **Cost.** Reuse the [desktop host's](../apps/windows/main.cpp) shared meter stream and 8 Hz background mode. Subscribe to visible fields, coalesce repeated readings and send state changes separately. Stop meter painting when hidden or minimized. Evaluate idle view reclamation using [WebView2 guidance](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/performance). Avoid a WebView, audio stream or polling thread per widget.

## First checks

- **Synthetic mix.** Extend the [control tests](../tests/control.test.mjs). Race a panel edit against Studio and a simulated shortcut. Mute only the selected mic while other sources keep their routes. Reject duplicate, timed-out and stale requests. Disable on stop, mark expired meters **No data** and wait for a fresh snapshot on return.
- **Window and input.** On isolated Windows, use an ordinary test window to check occlusion, pin and unpin, focus, tray recovery and minimized Studio. Test 100%, 150% and 200% scaling and display removal. Cover both languages, keyboard operation, [alternatives to dragging](https://www.w3.org/WAI/WCAG22/Understanding/dragging-movements.html), visible focus, reduced motion and [44 × 44 CSS pixel touch targets](https://www.w3.org/WAI/WCAG22/Understanding/target-size-enhanced.html).
- **Performance targets.** Hold the synthetic mix constant across tray alone, today's pad, one button, eight widgets and fully hidden panels. Log process-tree CPU, memory, messages per second and dropouts. Compare equivalent visible fields with the existing pad. Target zero additional audio streams, no new dropouts and zero meter paints per second for a hidden panel. Measure action to confirmed display separately with an initial P95 target of ≤ 200 ms. These targets await implementation and testing.
