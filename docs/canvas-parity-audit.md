# Canvas parity audit · 画布对照审计

Independent acceptance audit of the single-layer canvas against the pinned
upstream. Test and documentation only: no production code, no existing test or
branch was modified. Completed 2026-12-31 on Node v24.22.3, synthetic data,
one process.

| Pin | Value |
| --- | --- |
| FaderWeave base | `f9c427007b5fc07e42c8f95e10a19cc2501a1fe7` |
| Upstream | [ComfyUI_frontend `f139c90ddbb00255dc312dc386aeea0af560311e`](https://github.com/Comfy-Org/ComfyUI_frontend/tree/f139c90ddbb00255dc312dc386aeea0af560311e) |
| Audit tests | [tests/canvas-parity-audit.test.mjs](../tests/canvas-parity-audit.test.mjs) (26 tests) |
| Companion checklist | [canvas-verification.md](canvas-verification.md) |

## Follow-up on the single canvas · 后续复核

The table below describes the original audit at `f9c4270`. See the [current checklist](canvas-verification.md) for follow-up changes.

- **D1** · Period, F and the selection toolbar use LiteGraph framing. The [camera checks](../tests/desktop/fit_motion_checks.mjs) cover the 350 ms transition, external interruption and immediate placement with reduced motion. The explicit workspace Fit command retains the stable scrollbar calculation.
- **D3** · [Mixed frame checks](../tests/desktop/frame_members_checks.mjs) exercise enclosing frames, header hit order, pinned and shared members, selection recovery and common movement limits. The canvas stays flat.
- **N1 and N5** · The headless browser now checks [Hand mode](../tests/desktop/view_mode_checks.mjs), [gestures](../tests/desktop/gesture_checks.mjs) and [occupied scrollbars](../tests/desktop/camera_checks.mjs). Physical monitors, OS touchpad momentum and assistive technology still require separate checks.

## Method · 方法

The upstream was studied at the exact revision with a targeted blobless fetch,
not a full clone: `git init`, `git fetch --depth 1 --filter=blob:none origin
<sha>`, then checkout of only the paths listed under Traceability. Every blob
hash below was re-verified against [third_party/upstreams.json](../third_party/upstreams.json)
in this session and all of them match. Upstream's own expectation suites
(`LGraphCanvas.gesture.test.ts`, `CanvasPointer.deviceDetection.test.ts`,
`DragAndScale.viewportSize.test.ts`, `LGraph.compoundUndo.test.ts`,
`selectionResize.spec.ts`) were read as the acceptance baseline for the
corresponding Studio ports.

Everything in the audit file is **simulated evidence**: stubbed viewports,
wheel events, pointer timers and animation frames in Node. The stubs pin the
ported formulas and invariants; they cannot prove real-browser behaviour.
Real pointer, physical touchpad, mixed-DPI and accessibility questions stay
open and are recorded under Missing items, never as passes.

## Audited conclusions · 对照结论

| Area | Evidence | Conclusion |
| --- | --- | --- |
| Zoom anchor, clamp, snap | `DragAndScale.changeScale` vs upstream anchored-zoom cases | Parity holds. Golden values match upstream: anchor `133/109` immovable, offset round trip `17/-9`, clamp `0.25/4`, snap `1.005 → 1`, `1.02` kept, `roundToScaleOne=false` never snaps. |
| Wheel device branching | `WheelNavigation.processMouseWheel` vs `LGraphCanvas.processMouseWheel` (L3896–3943) | Formulas identical: `1.1` mouse steps, smooth trackpad factor `0.18`, pan factors `0.18`/`0.008333`, shift-maps-vertical, ctrl-or-Mac-meta gating, `preventDefault`. Divergence D4 applies. |
| Device detection | `CanvasPointer` vs upstream boundary suite | Parity holds at every boundary: pinch `< 10` strict, mouse `> 80` / secondary `>= 60` in mouse mode, `500ms` cooldown including refresh by blocked events, Linux buffer (single reused timer, `10ms` expiry, multiple-pattern high-res resolution), `dispose` cancels the timer. |
| Display scale 100/125/150/200% | `canvasCamera` over a scroll-quantizing viewport stub | The world point under a fixed pointer is held at all four scales; scroll quantization is absorbed by the board transform and never by node data; a full in/out cycle returns to exactly `100%` and the initial origin. Simulated only — see N3. |
| Edge pan | `calculateEdgePanSpeed` + `edgePan` frame loop vs `useAutoPan` | Speed curve identical (threshold `50`, stall `50`, reference `1000/60`, speed `15` = upstream `auto_pan_speed`). One outstanding frame, stop at rest, hidden/disconnected stop, blocked-scroll stop. Divergence D5 applies. |
| Marquee and hit test | `marqueeSelectsLinks`, `itemsInRect`, `hitWire`, `boardPoint` | Link gate matches both upstream call sites: it is evaluated against the **post-update** selection, so a plain marquee cuts cables only when it encloses nothing. Half-open point membership, touching overlap, strict containment and reroute points on the rectangle edge are pinned. `boardPoint` is zoom-independent; see D7. |
| Selection intent | `selectionIntent` port | Faithful conversion; the upstream truth table is pinned, including `sticky`, `selectOnly` and shift-beats-alt. |
| Undo and cancel | `canvas-journal` compound transaction, `canvasHistory` | One gesture over cards, bends and membership is one history step and restores together; an empty or cancelled gesture records nothing; an unchanged graph installs no tag; layout and graph stacks stay separate. |
| Traceability | `upstreams.json` + vendored headers | All six f139c90 entries cite the pinned revision; blob hashes are 40-hex; the execution-order pin stays on its own older revision `d782824…` and is asserted to differ. |

## Intentional divergences · 有意差异与验收

| # | Divergence | Expected acceptance |
| --- | --- | --- |
| D1 | `fitToBounds`/`animateToBounds` (0.75 margin, 300px minimum bounds, eased anchor animation, cancel on any external camera change) are not ported; Studio's `present(fit)` centres exactly with no animation. | Keep exact centring until animation is wanted. If added, it must cancel on any camera change and preserve the pointer anchor, mirroring upstream `advanceAnimation`. |
| D2 | Upstream's viewport-size cache, `readBrowserDpr` fallback and the 300×150 default-canvas special case are not ported; Studio reads `offsetWidth` directly and uses native scroll. | Any future port must keep the camera independent of the backing-store device pixel ratio. |
| D3 | Nested group recursion (`maxDepth`/`visited`, group sorting) is not ported; frames stay visual on the single-layer canvas. | A visual frame must never create a second editing level. |
| D4 | Upstream calls `graph.change()` on every wheel event; the Studio camera records no history for wheel pan/zoom. | `Ctrl+Z` after a wheel cycle must not move the viewport; wheel stays outside graph undo. |
| D5 | The ported edge-pan tick caps a stalled frame at `STALL_LIMIT_MS = 50`; upstream allows `max(50, observed frame interval)`, so a janky frame longer than 50ms pans proportionally more there. | Either align the clamp or document the Studio frame-loop guarantee. The audit test pins the current 50ms cap so any change is visible. |
| D6 | `mouseDrag` is deprecated upstream but live in the port; semantics are identical. | No behaviour change expected; treat as deprecated at the next port sync. |
| D7 | `boardPoint` rounds to integer world pixels and clamps drops to the board; upstream litegraph uses float canvas coordinates without clamping. | Sub-pixel rounding is acceptable for drop targets; the clamp must remain so a drop outside the board stays on it. |

## Missing items · 缺失与未验证

These are recorded as open, not as passes. None of them can be closed by
Node-only simulation.

| # | Open item | Gate | Expected acceptance |
| --- | --- | --- | --- |
| N1 | Real pointer gestures: capture loss mid-drag, drift threshold, double-click window, space drag from a title, read-only pan. | `npm run test:studio` browser checks (Chromium; not run in this environment). | Match the observable results of upstream `LGraphCanvas.gesture.test.ts`. |
| N2 | Physical touchpad and real `WheelEvent` deltas; OS-level delta scaling (libinput, momentum). | Manual on each OS. | Device classification survives real event streams; no mode flapping during a gesture. |
| N3 | Mixed-DPI physical session: cross-screen drag between different scales, DPR change mid-session, real scroll quantization patterns. | Manual multi-monitor session; already listed under 仍需验证 in [canvas-verification.md](canvas-verification.md). | The world point under the pointer is held across a screen change; no jump on DPR flip; the camera recomputes on resize. |
| N4 | Accessibility at 125–200% scale: focus visibility, reduced motion for any future fit animation, target size, screen reader for zoom controls. | Manual audit. | Keyboard controls and reduced motion keep working at every scale. |
| N5 | Real fit/scrollbar threshold behaviour at widths 966/967/973. | Browser check V. | Stable map and dimensions after the threshold transitions. |
| N6 | Graph-level compound undo parity: upstream treats one node removal with links, reroutes, widgets and geometry as a single undo. Existing canvas-history/canvas-links tests cover Studio's equivalent at graph level; this audit covers the visual-transaction level only. | Existing suites; no new gap found. | Keep the existing coverage; revisit if undo batching changes. |

## Reproduction · 复现

From a clean checkout of the base revision, with Node 24 and no npm install:

```sh
node --version                                                  # v24.22.3
node --test tests/canvas-parity-audit.test.mjs                  # 26 pass
node --test --test-concurrency=1 tests/canvas-*.test.mjs        # 110 pass
npm test                                                        # 272 pass
node scripts/check.mjs                                          # clean
```

Re-verify the upstream pins (read-only, targeted, no full clone):

```sh
git init /tmp/comfy-f139c90 && cd /tmp/comfy-f139c90
git remote add origin https://github.com/Comfy-Org/ComfyUI_frontend.git
git fetch --depth 1 --filter=blob:none origin f139c90ddbb00255dc312dc386aeea0af560311e
git rev-parse FETCH_HEAD:src/lib/litegraph/src/DragAndScale.ts
# 30c7f179fa569b3351a8f677a3f5631575a01896 — compare third_party/upstreams.json
```

## Traceability · 溯源

Upstream sources studied at `f139c90ddbb00255dc312dc386aeea0af560311e`
(blob hashes verified this session; ✱ marks the pins also recorded in
`upstreams.json`):

| Path | Blob |
| --- | --- |
| src/lib/litegraph/src/DragAndScale.ts ✱ | `30c7f179fa569b3351a8f677a3f5631575a01896` |
| src/lib/litegraph/src/CanvasPointer.ts ✱ | `e4a8751bdc639f430f64f9cae3cd8d45d28e30e1` |
| src/lib/litegraph/src/LGraphCanvas.ts ✱ | `ead97a001531c5f89aa26b08f84be989962dbec1` |
| src/lib/litegraph/src/LGraphGroup.ts ✱ | `04350fc4066904f73ceb1cadf64fb81e78167319` |
| src/lib/litegraph/src/measure.ts ✱ | `789d511a62f4688ec156d353ac5db1ed20d3ae52` |
| src/lib/litegraph/src/LGraphNode.ts ✱ | `3f9e21e4d4c170d99f3e74ad463eec1775c4e6db` |
| src/lib/litegraph/src/LGraph.ts | `b0483a51cc015f347661d7129524982d574c03fd` |
| src/core/selection/selectionIntent.ts ✱ | `1d01adfc17ddf48d45da63854501dd7ccd5428bd` |
| src/renderer/core/canvas/useAutoPan.ts ✱ | `92678a7dbbc5a9ebcef260629831f34e162a505c` |
| src/renderer/core/canvas/smartGuides/useAlignSelection.ts | `8026ca2a8520973057bd131f89007253d361b46c` |
| src/renderer/core/layout/utils/layoutMath.ts ✱ | `c030d830b6bd6e138d8c7f55a4bd71a17edf3654` |
| packages/graph-model/src/arrange/cornerResize.ts ✱ | `8fd45d1a9aa2b0bac7d13608cc3a47b091bdeece` |
| packages/graph-model/src/arrange/selectionResize.ts ✱ | `b153436ca19475d96970bc9a5ce6be1aa14fb3d2` |
| packages/graph-model/src/arrange/snapSolver.ts ✱ | `9dadd5d579a0aff6500147f818665a8c598f5fbe` |
| packages/graph-model/src/arrange/arrange.ts ✱ | `4166d99340abc771a477cea35d1cb89119c4b90a` |

Upstream expectation suites read as baseline: `LGraphCanvas.gesture.test.ts`
(`308a8d32`), `CanvasPointer.deviceDetection.test.ts` (`2c483877`),
`DragAndScale.viewportSize.test.ts` (`40ed0c05`), `LGraph.compoundUndo.test.ts`
(`714a4ce9`), `LGraphCanvas.interactionMode.test.ts` (`ac11ec48`),
`browser_tests/tests/selection/selectionResize.spec.ts` (`eebe17a7`).

This audit makes no perfect-fidelity claim. Audio guards, mute behaviour and
recording locks remain Studio-specific; a configured route is not verified
sound at the receiving end, and simulated gesture evidence is not a real
session.
