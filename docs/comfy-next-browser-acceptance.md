# ComfyUI parity browser acceptance · ComfyUI 对齐浏览器验收

Test-only preparation for the FaderWeave I canvas gates. The module
[comfy_next_checks.mjs](../tests/desktop/comfy_next_checks.mjs) adds actual
pointer, keyboard and viewport gestures that the existing browser fixtures do
not cover: the selection toolbox across drags, equal-gap labels with the Shift
grid override, no-op layout history, reroute branch and edge-pan gestures, and
real browser zoom geometry. It runs on the same synthetic host as every
[desktop browser check](../tests/desktop/browser.mjs): stopped engine,
synthetic devices, every non-origin request aborted, no real devices, no audio,
no GPU workloads and no screenshot-only assertions. Gesture provenance is the
pinned ComfyUI frontend f139c90 plus the Studio behaviour integrated at
`b0079e1`. The reroute branch and reroute edge-pan sub-checks require the
immutable reroute commits `65363ab`/`1595f2e`; on an E-only base they fail
loudly at the first C-specific assertion instead of skipping. See the
[canvas checklist](canvas-verification.md) for the surrounding manual gates.

## Fixtures and signature · 夹具与签名

`comfyNextChecks(create)` receives the runner's page factory and builds one
fresh page per gate - `create()` opens a fresh browser context, so every gate
gets isolated storage (1440 × 900, `reducedMotion: reduce`, `zh-CN`, synthetic
bridge, network aborted). Manual card positions stay local (`fw.canvas.v1.*`,
saved synchronously on release; [node-studio.md](node-studio.md)) and a scene
recall keeps them as edited, so gates that edit positions cannot share one
page. The synthetic host boots without a rack, and canvas keyboard travel
intentionally never undoes unrelated mixer entries, so the fixture is
established explicitly: every gate re-enters the graph view, adds the chain
`gain n1`, `gain n2` and `mix n3` (auto-wired `src>n1>n2>n3>out`; the mix card
keeps its B input free for the reroute branch target) and pins it as the
scene `Comfy acceptance`. Each gate then starts from a recall of that scene -
the only sanctioned history reset: `changeContext` empties both stacks and
remounts the canvas, while `loadScene` restores the exact racks and routes -
but not manual positions, which stay in the local canvas layout and survive
the recall (pinned positively by the equal-gap regression).
Card geometry returns exact in relative form: `place()` centers the content
on the live board width (`left=(w-minWidth)/2+370+...`) and the remount
recomputes that width from the current viewport, so a recall may translate
every card by one common offset - sizes and offsets between cards are the
invariants, never individual drift. The baseline pins the inserted fixture
geometry and chain in a per-page map at save time and asserts, after every
recall, the chain, the configured route, the card kinds, the exact relative
geometry under one common translation and both empty stacks, before a gate
gesture runs; later gates never inspect state an earlier gate may have
modified. Scenes persist through `localStorage` only, so no baseline action
reaches the host channel.
Each gate is also exported separately so staged runs can drive it directly;
a staged run must give every gate a fresh page for the same isolation reason.
Gates never close a page they did not create; `comfyNextChecks` closes each
context in `finally` and asserts per page that no `mix`, `start` or `record`
action ever reached the host.

| Export · 导出 | Actual gestures · 真实手势 | Key assertions · 关键断言 | Base · 基线 |
| --- | --- | --- | --- |
| `mixedSelectionChecks` | title click, Ctrl+click wire, Escape, Ctrl+click wire-only, card re-clicks, selection drag, Alt+F10, arrow roving, ArrowDown panel, mouse click on an arrange option, Ctrl+Z/Y | count 1 → 2 → 3 (wire joins), ambiguous delete hidden for the mixed set then card-only and wire-only labels, toolbar hidden mid-drag, focus stays on the viewport, roving tabindex, align panel opens, center alignment + reversible undo, empty selection hides the toolbar | E `b0079e1` |
| `equalGapChecks` | place two cards on a free row, drag a third 4 screen px short of the repeated gap, a mid-drag Shift drag, then a same-layout scene recall | `.fx-gap` labels show the matched distance, release lands on the slot (±1 px), guide layer clears, Shift releases the measurement and holds the 16 px grid, the recall preserves the edited local positions under one common translation with both stacks empty and the route and chain intact, and the edits must differ from the pinned baseline | E `b0079e1` |
| `historyChecks` | sub-threshold drag, drag + Escape cancel, committed drag, Ctrl+Z/Y | sub-threshold and cancel write no history (undo stays disabled); a committed move is one reversible entry | E `b0079e1` |
| `rerouteChecks` | Alt+click insert, plain knot drag, blur cancel, Shift+drag branch from the point, empty-canvas branch drop, held drag near the viewport edge | insert/drag are geometry-only and undoable in order; cancel adds no entry; branch arms `fx-wiring` with a ghost, leaves the point alone, adds one link from the wire source; empty drop opens the search menu; edge pan scrolls while held and stops with the gesture | insert/drag/cancel on E; **branch and pan need C `65363ab`** |
| `zoomGeometryChecks` | real Ctrl+wheel at a pointer, real plain wheel, `in`/`out`/`#zoom` buttons, fit, three real viewport resizes | zoom label tracks board scale, pointed world pixel stays put, plain wheel only pans in standard mode, ±10 % button steps, fit keeps the board inside the client area at 1024 × 640, 1280 × 760 and 1440 × 900 | E `b0079e1` |

## Runner integration hook · 集成钩子

The integrator adds three lines to [tests/desktop/browser.mjs](../tests/desktop/browser.mjs),
following the existing `--*-only` convention:

```js
import { comfyNextChecks } from './comfy_next_checks.mjs';
// next to the other --*-only flags in run():
if (process.argv.includes('--comfy-next-only')) return comfyNextChecks(create);
// and inside the !record-only block, after canvasToolsChecks(await create()):
await comfyNextChecks(create);
```

An optional `"test:comfy-next": "node tests/desktop/browser.mjs --comfy-next-only"`
script can alias the flag. No production module, no shared browser fixture and
no existing check is modified by this work.

## First run and prerequisites · 首次运行与前提

From a Git checkout with Node 24 (tested on 24.22):

```sh
npm ci --ignore-scripts          # playwright-core 1.66.1; no browser download
node tests/desktop/browser.mjs --comfy-next-only
```

The runner launches the system Chrome through `FW_BROWSER` (default `chrome`),
headless, with `--disable-background-networking`, `--disable-sync` and
`--disable-component-update`. Do not install or run Chromium for this gate. On a host without a usable GPU stack, `FW_BROWSER_SOFTWARE=1` adds the test-only `--disable-gpu` argument for software rasterization; these gates assert DOM geometry and gestures, never GPU performance.
One headless Chrome process serves all five gates on fresh isolated pages -
one context per gate, closed in sequence; the reroute pan sub-check zooms
until the board overflows, which is the only memory-sensitive step. Waits are bounded (`waitForFunction`/`waitForSelector` on deterministic
states, one 250 ms stability sample for the rAF pan stop). Playwright keeps a
disposable temporary profile; the module writes no files, records nothing and
opens no real device or session. Keep the run off active user sessions.

## Not yet verified at authoring time · 编写时尚未验证

Playwright was intentionally absent from this worktree, so the module was only
checked statically (syntax, import without Playwright, repository checks) at
authoring time. The first controlled headless run (2026-12-31, system Chrome,
software rasterization) booted after the desktop bundle manifest fix and then
failed inside the fixture: the shared drain pressed unguarded Ctrl+Z while the
global undo button still tracked a graph-link mixer entry that canvas travel
intentionally refuses to undo, and the fresh host has no rack for the assumed
n1/n2 cards. The fixture now establishes the chain explicitly and resets
through the pinned scene recall, with the baseline assertions above; the gate
assertions themselves are unchanged.

The second controlled headless run (2026-12-31,
`.private/supervisor-browser/20261231-040527.log`) booted fully and reached
the scene recall - empty undo and redo stacks, preserved route and chain -
then failed the baseline's absolute geometry comparison: every card
translated by the same +82 px in x, with y, widths and heights identical.
That uniform offset is what `place()` produces when the remount recomputes
the board width, so the absolute origin is view-dependent. The baseline now
stores the save-time fixture geometry and chain per page, recalls before any
inspection and compares exact relative geometry under one common translation;
the gate assertions themselves are unchanged.

The third controlled headless run (2026-12-31,
`.private/supervisor-browser/20261231-043513.log`) confirmed the
relative-geometry baseline end to end: bootstrap, the saved scene recall,
both empty stacks, the configured route and the real mixed cards+wire
selection (`.fx-arc.canvas-selected` 1, count 3). It then failed the
mixed-set delete-title assertion, which expected the link label. The
production contract hides the ambiguous delete for a mixed set
(`delete: cardsOnly || links || knots` in
[canvas-toolbox.mjs](../apps/studio/canvas-toolbox.mjs), pinned by the
selection-toolbar test); only the card-only and wire-only projections expose
it, each with its own label. The gate now asserts delete hidden for the
mixed set, the card-only label after Ctrl+clicking the wire out, the
wire-only link label after Escape plus a real Ctrl+click, and restores the
two-card selection with real clicks before the drag gestures. No assertion
was weakened and no production module changed.

The isolated Chromium run of 2026-12-31 05:35 passed `mixedSelectionChecks`
and `equalGapChecks` in full and then failed the `historyChecks` baseline:
after the equal-gap gate moved the cards, the recall preserved the edited
positions instead of the pinned fixture geometry (relative x offsets 302/630
instead of 256/512). That is the intended production contract - manual
positions stay local in `fw.canvas.v1.*`, keyed to the layout, saved
synchronously on release, while `loadScene` restores the mix and resets
history - not a bug. `comfyNextChecks` now runs every gate on its own fresh
page from the `create()` factory, closes each context in `finally` and
enforces the zero host-action rule per page; the equal-gap gate additionally
pins the contract positively: after its edits, the same-layout recall keeps
the edited relative positions, empties both stacks and preserves the route
and chain, and the edits must differ from the pinned baseline so the check
cannot be vacuous. Gates 1 and 2 are confirmed by that run; gates 3-5 await
the next monitored run.

No hardware, real-device or audio claim is made by this module.
