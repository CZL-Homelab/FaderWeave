# Numeric-entry coverage audit

Date: 2026-07-01 (audit of the tree at `9c51dad` — *Add shared numeric-entry
helper for range inputs*, which added `apps/console/numeric-entry.mjs`).
Scope: `apps/`, `packages/`, `services/`. Method: grep only — `input[type="range"]`,
`role="slider"` / `role="spinbutton"`, `type="number"`, `data-numeric`, custom
drag/value controls (`fx-value`, `fx-xy`, `wf-pad`, deck/panel steppers,
pan/balance, zoom, motion), plus native-widget checks (`QSlider`, `NSSlider`,
`TrackBar`, `spin`) in `apps/linux`, `apps/macos`, `apps/windows`, `apps/native`.

Rule applied: **every slider-equivalent numeric control supports direct typing**.

No source files were changed by this audit. Missed controls are recorded here
only; fixing them is out of scope.

## Summary

- **Covered (already in tree):** 2 controls — workflow inspector
  number+range pairs, canvas-widget `fx-value` / `.fx-entry`.
- **In flight (other agents, not re-flagged):** 7 areas — see §2.
- **Missed:** 4 controls — see §3. One further borderline item (theme
  bypass opacity) is flagged as missed-but-low-priority; it is a
  presentation-only slider, not an audio control.
- **Not slider-equivalent / read-only:** everything else enumerated in §4.

## 1. Already covered

| Control | Evidence | Support |
| --- | --- | --- |
| Workflow inspector parameter: paired `type="number"` + `type="range"` | `apps/studio/workflow.mjs:393-395` (`data-wf-number` / `data-wf-range`) | Direct typing via the paired number input; slider drives the same value. |
| Canvas-widget parameter rows: `role="slider"` + hidden `.fx-entry` text input | `apps/studio/canvas-widget.mjs:204-209`; entry handling `:258-290` | Click / Enter turns the value into an editable text field; validates against `p.min`/`p.max` and steps. |

## 2. In flight — do not re-flag

These have no `data-numeric` marking in the audited tree (the sibling
branches were all still at `9c51dad` when checked), but they are owned by
other agents under the `numeric-entry-*` series:

| Control | Evidence | Owning area |
| --- | --- | --- |
| Console mixer fader (`data-field="fader"`, 0–1000, `aria-valuetext` dB) | `apps/console/ui.mjs:131-132` | console mixer / inspector |
| Console send sliders (`data-field="send"`) | `apps/console/ui.mjs:175` | console send / pan |
| Console pan / balance (`data-field="pan"`) | `apps/console/ui.mjs:207` | console send / pan |
| Graph send slider (`#graph-send`) | `apps/console/graph.mjs:62-63` | graph-send |
| Submix faders | `apps/studio/submix.mjs:132-133` | submix faders |
| Ambience wet sliders (`data-*-level`) | `apps/studio/ambience.mjs:52` | ambience wet sliders |
| Canvas-widget XY pad (`.fx-xy`, drives params 0/1) | `apps/studio/canvas-widget.mjs:194-198, 219-244` | canvas XY pad |
| Deck gain steppers (`.trim` ±1 dB) | `apps/studio/deck.mjs:32-34, 376` | deck / panel gain |
| Control-pad gain steppers (`.trim` ±1 dB) | `apps/studio/panel-view.mjs:63-70` | deck / panel gain |

Note: the console `edit()` helper at `apps/console/app.mjs:322-336` only
applies slider `input` events and double-click reset; it is not a typing
path. The in-flight console work presumably adds the `data-numeric`
marking / `bindNumericEntries` call — verify after merge, since no
`data-numeric` occurrence exists anywhere in the audited tree outside
`apps/console/numeric-entry.mjs` itself (`grep -rn data-numeric`).

## 3. Missed controls

### 3.1 Phone companion gain stepper — MISSED (priority)

- **Where:** `apps/remote/index.html:100-102` (`[data-action="down"]`,
  `<output data-gain>`, `[data-action="up"]`); logic in
  `apps/remote/phone.mjs:115-120` (readout/disabled state) and
  `apps/remote/phone.mjs:365-367` (±1 dB clamp −60…12).
- **Current support:** stepper only. The gain is a read-only `<output>`;
  no text input, no `role="slider"`, no typing path.
- **Why missed:** the phone client is a separate surface from the
  in-flight deck/panel gain work; it has its own render/apply path
  (`apps/remote/phone.mjs:408-` event delegation, request at `:376`).
  It is the only writable gain control in the repo with no range input
  at all, so `bindNumericEntries` cannot cover it — it needs a
  tap-to-type readout (or a range input) wired through the same
  `control` request shape.
- **Rule:** slider-equivalent numeric control (stepper + numeric
  readout, same −60…12 dB domain as every fader). Should get numeric
  entry.

### 3.2 Workflow canvas pad (`.wf-pad`, EQ bands / XY) — MISSED

- **Where:** `apps/studio/curves.mjs:69-81` (`<div class="wf-pad"
  data-wf-pad="eq|xy" tabindex="0" role="group">`, drag handles
  `[data-wf-handle]`); drag handling `apps/studio/workflow.mjs:631-638`,
  arrow-key adjustment `:980-988` (step = `p.step`, Shift ×10, EQ
  frequency axis ≈2%); readout is a read-only live region
  `apps/studio/curves.mjs:104` (`#wf-read`, set in `paintPad` `:104`).
- **Current support:** drag + arrow keys only. No numeric entry for
  either axis; the inspector sliders for the same node do have paired
  number inputs (§1), but the pad itself does not expose them.
- **Why missed:** distinct from the in-flight canvas-widget XY pad
  (`.fx-xy`, `apps/studio/canvas-widget.mjs:194`). The pad edits two
  parameters at once (frequency/gain for EQ, X/Y for XY nodes) and
  needs per-axis entry, not a single-value helper.
- **Rule:** slider-equivalent (2-D slider with keyboard equivalents).
  Should get numeric entry.

### 3.3 Console graph zoom readout — MISSED

- **Where:** `apps/console/graph.mjs:83-85` (`[data-action="out"]`,
  `<button id="zoom">100%</button>` / `<output id="zoom">`, `[data-action="in"]`);
  behaviour in `apps/console/app.mjs:358-363` (`zoom()`: clamp
  25–200 %, ±10 % steps, `fit` / `arrange`) and
  `apps/console/graph.mjs:587, 592` (click resets to 100 %; buttons
  step by 0.1).
- **Current support:** step buttons + click-to-reset only. The
  readout is not editable; there is no way to type a percentage.
- **Why missed:** zoom is not a `range` input, so the shared helper
  does not apply; no agent owns graph zoom in the series.
- **Rule:** numeric control with a typed domain (25–200 %). Should
  get numeric entry (percent input on the readout).

### 3.4 Workflow (effect-graph) zoom — MISSED

- **Where:** `apps/studio/workflow.mjs:157-159` (`.wf-zoom`:
  `out` / `reset` labelled `100%` / `in` / `fit`); behaviour
  `:264-272` (`zoom(value)` clamps 0.025–2.2) and `:742-744`
  (`in`: ×1.18, `out`: ÷1.18, `reset`: 1); wheel zoom `:939`.
- **Current support:** step buttons + wheel only. The `100%` reset
  button is a plain button (`control()`, `:91`); no readout element
  and no typing path.
- **Why missed:** separate canvas from the console graph (§3.3);
  not covered by any in-flight branch.
- **Rule:** numeric control (scale factor). Should get numeric entry
  (percent input on the reset/readout control).

### 3.5 Theme bypass opacity — MISSED, low priority (presentation only)

- **Where:** `apps/console/theme.js:343` (`#bypass-opacity`,
  `type="range" min="10" max="60"`, `<output>`) with preview at
  `:356-359` and apply at `:361-368`.
- **Current support:** range only, no `data-numeric`, no paired input.
- **Why flagged:** it is a genuine `input[type="range"]` with a
  numeric readout, so it falls under the stated rule. It is
  presentation-only (canvas bypass tint), not an audio/mix control,
  and lives in the theme dialog — hence low priority. A `plain`
  format entry via the shared helper would close it.

## 4. Checked and not slider-equivalent / not missed

| Item | Evidence | Verdict |
| --- | --- | --- |
| `type="number"` already typed | `apps/studio/workflow.mjs:393` (paired, §1); `apps/studio/alignment.mjs:22` (delay ms); `apps/studio/send-preview-panel.mjs:64` (preview gain); `apps/studio/view.mjs:226` (Hydra port) | Already direct-entry; no change needed. |
| Control-pad processor parameter cards | `apps/studio/panel-view.mjs:20-42` (`parameterCard`) — explicitly “View only”, locate button only, no write path | Read-only by design; not a missed slider. |
| Control-pad `send` / `paths` / meter fields | `apps/studio/panel-view.mjs:74-76, 90-97` | Read-only readings. |
| `fx-step` ± buttons on canvas-widget rows | `apps/studio/canvas-widget.mjs:200-203` | Paired with the `.fx-entry` typing path (§1). |
| `meter` elements (peaks) | `apps/remote/index.html:96`, `apps/studio/workflow-host.mjs:106` | Read-only level displays. |
| Selects / checkboxes / radios / text fields | e.g. `apps/studio/canvas-navigation.mjs:177, 226`; `apps/studio/submix.mjs:123, 130, 136` | Discrete choices, not numeric sliders. |
| Motion toggle | `apps/console/graph.mjs:82`, `apps/console/app.mjs:386-391` | Boolean toggle. |
| Media transport (play/pause/stop, elapsed) | `apps/studio/media.mjs:87-92` | No seek/slider control exists. |
| Canvas minimap / node drag / wire drag / resize handles | `apps/studio/canvas-map.mjs`, `apps/studio/canvas-sizing.mjs:22-28` | Free-position geometry, not a numeric value control. |
| Native hosts: Linux (Qt), macOS (AppKit), Windows (Win32) | `apps/linux/desktop/`, `apps/macos/desktop/`, `apps/windows/` — grep for `QSlider`/`NSSlider`/`TrackBar`/`spin`: no hits; `apps/windows/pad.cpp:55-76` creates only a host window; all numeric UI is rendered in the WebView | No native slider controls exist to audit. |
| `apps/native` (portable core) | DSP / bridge only; `apps/native/self_test.hpp:119-121` drives a DOM range in tests | No UI controls. |
| `services/` (local server, MCP, remote companion backend) | `services/remote.mjs:218-223` validates `{field, value}` payloads; no UI | No controls; the phone UI gap is §3.1. |
| `packages/` | Model/compiler code only | No controls. |

## 5. Suggested follow-up (not done here)

1. Phone gain tap-to-type (`apps/remote/phone.mjs`) — highest user
   impact; needs its own entry path, not `bindNumericEntries`.
2. `.wf-pad` per-axis entry (`apps/studio/curves.mjs` /
   `apps/studio/workflow.mjs`).
3. Zoom percentage entry on both canvases (`apps/console/graph.mjs`
   + `apps/console/app.mjs`; `apps/studio/workflow.mjs`).
4. `#bypass-opacity` `data-numeric` marking (`apps/console/theme.js`)
   once the console binding lands.

After the in-flight branches merge, re-run `grep -rn data-numeric
apps` to confirm §2 is actually marked, and re-check that the
console `edit()` path (`apps/console/app.mjs:322`) is not bypassed
by the new entries (the helper dispatches `input` + `change`, which
`edit()` already consumes).

## Follow-up resolution (2026-07-02)

All §2 in-flight areas and the §3 missed controls landed in PR #81
(`develop` `b9679cc`) and the follow-up integration `feat/numeric-entry-followup`
(head `fd2e864`, PR #86). The §3.1 phone entry needed a trusted
absolute-gain command because the old ±1 protocol cannot carry typed
jumps.

| Item | Status | Evidence |
| --- | --- | --- |
| §3.1 Phone gain | **Implemented** — tap-to-type readout + sign toggle; typed commits use a new `gain-set` command in [-60, 12] through server → Studio host → client; steppers keep the ±1 `gain` path | `bf08575` (editor), `d68b230` (host + client), `48e6660` (server), `5cbc9b4` (sign toggle); tests `tests/numeric-entry-phone.test.mjs`, `tests/remote.test.mjs` (real handler, -7.5), `tests/control.test.mjs` (real host, -7.5 exact write, mute/other rows unchanged), `tests/remote-phone.mjs` (real pointer/keyboard events + sign tap; the returned view is a local fixture, so the browser leg is layered evidence, not a live service+host chain) |
| §3.2 Workflow `.wf-pad` | **Implemented** — Enter / Shift+Enter focus the paired inspector number input (existing `parameterEdit()` path) | `29d7bb2` |
| §3.3 Console graph zoom | **Implemented** — click/Enter opens a percent editor [25, 200]; unchanged Enter resets to 100%, dblclick resets directly; keyboard `0` sets the camera scale in place (no remount, selection preserved) | `0a827b0`; regression fixes `comfy_next_checks` / `camera_checks` / `fit_motion_checks` |
| §3.4 Workflow zoom | **Implemented** — `.wf-zoom` reset readout opens a percent editor [3, 220] | `0a827b0` |
| §3.5 Theme bypass opacity | **Implemented** — click/Enter on the readout edits 10–60; Enter previews through the same `input` path as a drag; Esc/blur restore; draft still requires Apply | `627ed93` |
| Console vertical fader (§2) | **Implemented** — typed 0.1 dB commits the exact model value via a transient exact marker; the 0–1000 slider position is only an approximation; -60 keeps close semantics | `baade8c`, `f078911` (browser round-trip -59.9/-60/undo) |

Reset behaviour after the follow-up: zoom step buttons (±10 %) and
fit are unchanged; only the former click-to-reset became
editor-open, with Enter-on-unchanged and dblclick as the two reset
paths, and keyboard `0` resetting the camera directly. Focus returns
to the readout after commit/cancel; Esc/blur never write; undo
routing is unchanged because commits still go through the existing
model/render paths.
