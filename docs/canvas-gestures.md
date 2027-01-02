# Canvas gesture guide

[简体中文](canvas-gestures.zh-CN.md) · [Canvas guide](node-studio.md) · [Verification checklist](canvas-verification.md)

This is a gesture reference for the single audio canvas. It lists what to press or drag, what that changes, and what it never changes. It does not rewrite the [canvas guide](node-studio.md) or the [verification checklist](canvas-verification.md): for patching, inserting on a wire, parameters, templates as a whole, or acceptance checks, use those pages.

Every gesture below was checked against the merged `develop` tree. Gestures that exist only in research models or unmerged work are not presented as canvas features; see [Production limits and research-only models](#production-limits-and-research-only-models).

## How to read this guide

- **Changes** names the effect of the gesture. Most entries here move, select, reveal or hide something on the canvas. A few add an unconnected node or stage a cable. None of them is a shortcut for starting the mix, changing a device assignment, or recording.
- **Never changes** is the safety boundary. Unless a row says otherwise, a gesture never changes audio, mutes, routes, permissions, or a saved scene. Layout and appearance choices are local to the current workspace or browser profile.
- Keyboard shortcuts are the ones bound when the canvas has focus and the pointer is not in a text field, slider, or other control. `Ctrl` also covers `Cmd` on macOS where the code treats them alike.
- A gesture that only shows a card, a preview, or a fit is configuration only. It does not prove sound at the receiving end. Check delivery at the receiver.

## Select with the marquee

The marquee draws a rectangle and selects what it covers.

| Press / drag | Changes | Never changes |
| --- | --- | --- |
| Drag-mode: **Ctrl/Cmd-drag** from empty canvas or from an effect-card title | Starts a marquee instead of moving the card. Cards, fully enclosed frames, and reroute points inside the rectangle are selected. | Card positions, audio, mutes, routes |
| Standard mode: **drag on empty canvas** | Same rectangle selection, without needing Ctrl. | Card positions, audio, mutes, routes |
| Hold **Shift** for the rectangle | Adds the covered items to the selection made before the rectangle. | The previous selection is kept, not replaced |
| Hold **Alt** for the rectangle | Removes the covered items from the selection made before the rectangle. | Items outside the rectangle stay selected |
| **Esc** during or after the rectangle | Restores the selection from before the gesture. | Audio, mutes, routes |
| Rectangle that covers no card, with neither Shift nor Alt held | Wires the rectangle crosses are selected instead. | The wires themselves |

Drag mode is the default navigation mode. In Standard mode a plain drag on a card moves it; use the background for the marquee. In Drag mode a plain drag on empty canvas pans, so Ctrl/Cmd is what turns it into a marquee.

## Move cards

Dragging a card title moves the card. The keyboard move below is the same layout-only operation, in one snap step.

| Press / drag | Changes | Never changes |
| --- | --- | --- |
| **Shift + Arrow** with cards selected | Moves every selected, unpinned card by 16 logical pixels in that direction. The move commits on key release as one history entry, so **Ctrl+Z** undoes it as one step. | Pinned cards, frames selected by header, wire and reroute extras, selection and focus, audio, mutes, routes, permissions, saved scenes |
| Drag a card title, holding **Shift** | Moves with grid snapping. | Audio, mutes, routes |

`Shift + Arrow` does nothing when the selection contains only pinned cards, a frame header, or wire extras; those move through a drag instead. `Esc` does not cancel a held `Shift + Arrow` move — release the key and use undo if you want it back.

## Pan, zoom and frame the view

Navigation changes the viewport only. It never moves a card in the graph.

| Press / drag | Changes | Never changes |
| --- | --- | --- |
| **Ctrl + wheel** (Standard mode) | Zooms around the pointer. The wheel alone pans in Standard mode; in Drag mode the wheel alone zooms. | Node positions, audio, mutes, routes |
| **Alt + `=`** / **Alt + `-`** | Zooms by one step, in or out. | Node positions, audio, mutes, routes |
| **`.`** or **`F`** | Frames the selection, or the whole graph when nothing positionable is selected. | Node positions, audio, mutes, routes |
| **`0`** | Resets the scale to 100% in place. It does not recenter or reframe the view. | View position, node positions, audio |
| **Fit** button | Fits the whole workspace in the viewport. | Node positions, audio, mutes, routes |
| **H** / **V** | Hand pans from anywhere, even over a card or a cable. **V** returns to Select and editing. | Selection, wheel settings, audio |
| Background drag (Drag mode), **Space-drag**, or **middle-drag** | Pans. | Node positions, audio |
| **Alt + Shift + M** | Toggles the minimap. Dragging or scrolling inside it recentres the view on that point. | Node positions, audio |

There is no single **Reset View** button or key on `develop` that resets both position and scale together. Use **`0`** for scale and **`.` / `F`** or the **Fit** button for framing. A drag, wheel move, or `Esc` stops an animated framing transition; reduced-motion settings make framing immediate.

## Find existing nodes

Find locates a card that already exists. It is the only entry point that does this: there is no global Find shortcut.

| Press / drag | Changes | Never changes |
| --- | --- | --- |
| **Find node** button | Opens the find panel for the current canvas. Hidden cards are left out of the results; locked cards are flagged but still only navigable. | Nodes, layout, audio, mutes, routes |
| Type in the panel | Filters existing cards by name, catalog label, or alias. | Nodes, audio, mutes, routes |
| **Arrow Down** / **Arrow Up** | Moves through the results, wrapping around at either end. | Nodes, audio |
| **Enter** on a result | Selects the card, frames it, and focuses it. | Layout record, history, audio, mutes, routes, saved scenes |
| **Esc** | Cancels the find session. | Nodes, audio |

Find never creates a node, never calls a patch or edit command, and never writes a layout record or history entry. If the target disappears, changes kind, or becomes hidden before `Enter`, the commit is stale and navigates nowhere. Locating a card proves only that the card exists in the configuration.

## Add unconnected nodes

The node library and the background search both add **detached drafts**: nodes placed on the canvas with no cable attached. Adding one is not wiring it.

| Press / drag | Changes | Never changes |
| --- | --- | --- |
| Click a **Node library** entry, or search, use **Arrow keys** / **Home** / **End**, then **Enter** | Adds an unconnected node in the current send or bus. | Existing cables, audio, mutes, routes |
| Drag a library entry onto the canvas viewport | Adds an unconnected node at the drop point. Dropping on the panel itself, a card header control, or anywhere else does nothing. | Existing cables, audio, mutes, routes |
| Double-click empty canvas, press **Tab**, or right-click empty canvas | Opens the draft search. Choose a send or bus, then a node; arrows move through the results and **Enter** creates an unconnected node at the pointer. **Esc** goes back or closes the search. | Existing cables, audio, mutes, routes |

Drafts count towards the node limits, like any other node. A draft becomes part of the mix only when you wire it explicitly. Inserting on a wire is a different gesture that does change the path; it is covered in the [canvas guide](node-studio.md), not here.

## Card and frame keys

These keys act on the current selection. The context menu shows the same actions with the same shortcuts.

| Press | Changes | Never changes |
| --- | --- | --- |
| **`L`** | Toggles link visibility for the selected effect cards. If the selection is mixed, the first press unifies it to shown. Ports stay available either way. | DSP, audio, mutes, routes, saved scenes |
| **`P`** | Pins or unpins the selected card(s). A pinned card stays put when dragged. | Audio, mutes, routes |
| **`P`** on a frame header or with a frame selected | Pins or unpins the frame. A pinned frame cannot be moved or resized, but cards inside it can still be moved and edited. With a frame and cards selected, each explicit item toggles once. | Card pins, audio, mutes, routes |
| **Alt + C** | Collapses or expands the selected cards. Double-clicking a card title does the same. Ports and power stay usable while collapsed. | Audio, mutes, routes |
| **F2** | Renames a single selected card, or a focused frame. **Enter** commits, **Esc** cancels, and a blank name restores the original. | Device names, mixer names, audio, mutes, routes |

Pinning and collapsing are local layout and appearance choices. They are undoable and stay out of the audio plan. `L` is a two-state toggle for the selection, not a three-state cycle.

## Anchored drafts

An anchored draft stages one end of a future cable before the other end exists. Arm the mode first, then drag.

| Press / drag | Changes | Never changes |
| --- | --- | --- |
| **Anchored draft** toolbar button | Arms or disarms the mode. The button shows its armed state. Only one anchored draft can exist at a time. | Live wires, routes, audio |
| Drag from an **output port** or a **wire segment** while armed | Anchors the source end and leaves a dangling free end. The draft is session-only visual state. | Existing live wires, audio, mutes, routes, permissions, saved scenes |
| Release on a free input | Commits only through the validated cable path, and only when the port is compatible, the destination is free, no feedback loop would form, and editing is allowed. Otherwise the draft stays dangling with a refusal reason. | Mutes, permissions, saved scenes |
| **Esc**, the **Cancel** button, losing focus, or switching scope | Removes the draft and disarms. | Live wires, audio, mutes, routes |

A draft never removes, bypasses, or mutates an existing live wire. It never changes a route, a mute, a permission, or a saved scene. Dropping on the wrong side of a wire, an occupied input, or an incompatible port leaves the draft dangling instead of forcing a change.

## Compare template revisions

Comparison is read-only. It shows what changed between two saved versions of a group; it never places anything.

| Press / click | Changes | Never changes |
| --- | --- | --- |
| Save two versions under different names, open **Templates**, select the original, choose **Compare revisions**, then select the second V1 snapshot | Lists field changes and added or removed internal wires between the two versions. The button stays disabled until at least two templates exist. | The template library, the canvas, audio, mutes, routes |
| Select a section or **Group** | Narrows the list to that part. | The comparison itself |
| **Hide layout and style** | Hides positions, sizes, colors, and shapes. Note text and wires stay visible. | The comparison itself |
| Change the second template | Clears the current filters. | The library, the canvas |
| **Back to templates** | Returns to the library, keeping your destination choices. | The library, the canvas |

Sections match by position and nodes by local ID, so saving the two versions in a different order can change the matches. Comparison never writes to the library and never places effects. Placing a template is a separate action.

## Production limits and research-only models

The canvas gestures in this guide operate inside the production limits, which do not change:

- Production is **8 inputs × 8 outputs**, Studio **starts stopped**, and recording is **one post-limiter bus at a time**, only after local foreground confirmation.

The following are **offline or research models with synthetic data only**. They have no canvas gesture and are not production limits:

| Model | Where it lives | What it is not |
| --- | --- | --- |
| Sparse routing tiers of 16, 32, 64, and 128 inputs × outputs | Test fixtures under `tests/` and `tests/research/`, summarised in [Sparse routing in memory](sparse-routing-prototype.md) and [P2 offline routing checks](p2-interface-boundaries.md) | A supported channel count. The measured send counts and timings are configuration benchmarks on synthetic data, not hardware mixing capacity. |
| Latency alignment models (native latency compensator, stem-clock frame model) | Native and test models using synthetic frames | A measurement of hardware latency. The separate manual **Output timing** setting in [Routing and live controls](routing-controls.md) is a user-entered delay of 0–250 ms that resets on stop; it measures nothing either. |
| Take-authorization gate | A native decision layer with synthetic tests | A canvas gesture or a recording arm. It does not create a recording, and recording still requires fresh local foreground approval for a new destination. |
| Stem-clock 65,536-frame figure | A test queue capacity and overflow case in the stem-clock model | A multitrack production limit. Production recording remains one post-limiter bus. |

Do not quote the 16 / 32 / 64 / 128 tiers or the 65,536-frame figure as limits Studio enforces or as capacities it has been shown to meet on hardware.

## What this guide does not prove

- Gesture checks run against stopped, synthetic scenes and browser fixtures. They do not verify real devices, acoustic feedback, receiving endpoints, or long-run stability. See the [verification checklist](canvas-verification.md) for what was actually measured and the [verification guide](verification.md) for hardware checks.
- Finding, framing, previewing, or locating a card is configuration only. A visible wire in the canvas shows that a route is configured; it does not prove sound arrives at the receiving end.
- If a gesture is not listed here, it is either covered by the [canvas guide](node-studio.md) or it is not a feature on `develop`. Do not assume a shortcut exists because it exists in another graph editor.
