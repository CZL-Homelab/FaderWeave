// SPDX-License-Identifier: AGPL-3.0-only
// FaderWeave I · canvas pointer-loss checks for the single canvas.
// 画布指针丢失检查：无头合成手势。纯 Node 门禁在本文件内可直接运行；
// 浏览器 gate 已按 runner 约定导出，但本环境未运行，不作通过声明。
//
// Test-only module. This work adds one new file and changes no production
// module, entry point, existing check or shared document. It covers the N1
// pointer-loss family of docs/canvas-parity-audit.md - capture loss
// mid-drag, pointercancel, window blur and the drift threshold - against the
// real Studio gesture lifecycle in apps/studio/canvas-frames.mjs
// (start/move/finish, equal-gap guides, marquee, selection sizing, duplicate
// commands) on the synthetic DOM of tests/canvas-dom-shim.mjs. There are no
// devices, no audio, no browser and no real host actions anywhere in this
// module; every assertion runs on synthetic scenes in one Node process.
//
// Gesture provenance · 手势契约来源
// ---------------------------------
// Upstream reference: ComfyUI_frontend f139c90ddbb00255dc312dc386aeea0af560311e,
// src/lib/litegraph/src/LGraphCanvas.gesture.test.ts (blob
// 308a8d32d6f857de62f9eeed5421f7a2f75a9b2d) and its canvasHarness fixture.
// The upstream scenarios pinned here by name:
//   "cancels an active drag when the element loses pointer capture"
//   "ignores lost capture for a different pointer"
//   "forwards movement within the drift threshold to onDrag"
//   "drag past the drift threshold selects and moves the node"
//   "cancel while pressed drops the click"
//   "cancel discards the rectangle and the selection change"
// Two recorded Studio divergences, pinned as Studio contract, not upstream:
//   1. Upstream "cancel while dragging keeps and finalizes the moved
//      position"; Studio restores every cancelled gesture and records nothing
//      (docs/canvas-parity-audit.md, "Undo and cancel"). These checks assert
//      the Studio contract: restore, no history, no persistence.
//   2. Upstream listens for lostpointercapture on the capturing element
//      itself; Studio listens on the viewport, an ancestor of the captured
//      title/card. The Node shim dispatches events with capture/bubble phases,
//      so both a bubbling dispatch at the capture target and a direct dispatch
//      at the viewport exercise the production handler. Whether real Chromium
//      propagates lostpointercapture from a descendant capture target to the
//      viewport listener is the one contract this workspace cannot settle;
//      the deferred browser gate below carries the discriminating experiment
//      (a real capture steal). If it fails there, record it as a product
//      defect with the gate as the minimal repro: a viewport-only listener
//      would leave a lost card drag active until pointerup, which commits the
//      moved position instead of restoring it.
//
// What ran here · 本环境已执行内容
// ---------------------------------
// Only the pure-Node gates below, on Node 24 with the synthetic DOM shim:
// static syntax (node --check) and `node tests/desktop/pointer_loss_checks.mjs`.
// No browser was started, nothing was compiled or installed. The browser gates
// are exported for the Windows headless gate and are explicitly NOT RUN and
// NOT PASSED here; the runner hook is documented above pointerLossChecks for
// the integrator and was not applied to tests/desktop/browser.mjs.

import assert from 'node:assert/strict';
import { pathToFileURL } from 'node:url';
import { canvasFrames, canvasLayout } from '../../apps/studio/canvas-frames.mjs';
import { createDom, fire } from '../canvas-dom-shim.mjs';

// ---------------------------------------------------------------------------
// Synthetic fixture · 合成夹具
// ---------------------------------------------------------------------------
// Three gain cards on one board, mounted through the real canvasFrames and the
// real keyed canvasLayout (fw.canvas.v1.*, docs/node-studio.md). The card
// elements mirror what apps/studio/canvas-widget.mjs generates: section.fx-
// card with data-fx-key/kind/pinned/collapsed, inline size and the
// --fx-base-height baseline refresh() reads. Everything a gate asserts runs
// on production code; only the surrounding page is synthetic.
const CARD_W = 212, CARD_H = 120;
const BOARD_W = 2400, BOARD_H = 1600;
const VIEW_W = 1100, VIEW_H = 700;
const BASELINE = [['ptr/n1', 100, 100], ['ptr/n2', 420, 100], ['ptr/n3', 740, 100]];
const BASE_POSITIONS = { 'ptr/n1': { x: 100, y: 100 }, 'ptr/n2': { x: 420, y: 100 }, 'ptr/n3': { x: 740, y: 100 } };
const SLOT = 'fw.canvas.v1.pointer-loss';
// n2 left edge + 320 lands exactly on n3's left edge: the 6 px edge snap of
// apps/studio/canvas-guides.mjs must show real guide elements mid-drag, which
// is the residue material the loss paths have to clear.
const GUIDE_MOVE = { dx: 320, dy: 0 };

function nodeFixture({ guides = true } = {}) {
  const dom = createDom();
  // The shim's window ignores addEventListener, but production registers
  // window.addEventListener('blur', ...) once per canvasFrames. Install a
  // signal-aware registry so the real blur path is captured and dispatched
  // like a real window switch. Harness-only; no production change.
  const winListeners = new Map();
  dom.win.addEventListener = (type, fn, options = {}) => {
    if (!winListeners.has(type)) winListeners.set(type, []);
    const list = winListeners.get(type);
    list.push(fn);
    if (options.signal?.aborted) list.pop();
    else options.signal?.addEventListener('abort', () => {
      const index = list.indexOf(fn);
      if (index >= 0) list.splice(index, 1);
    }, { once: true });
  };
  dom.win.removeEventListener = (type, fn) => {
    const list = winListeners.get(type);
    const index = list ? list.indexOf(fn) : -1;
    if (index >= 0) list.splice(index, 1);
  };
  const blurWindow = () => {
    for (const fn of [...(winListeners.get('blur') ?? [])]) fn({ type: 'blur', target: dom.win });
  };

  const viewport = dom.doc.createElement('div');
  viewport.className = 'viewport';
  viewport.style.width = VIEW_W + 'px';
  viewport.style.height = VIEW_H + 'px';
  viewport._rect = { left: 0, top: 0, width: VIEW_W, height: VIEW_H };
  const board = dom.doc.createElement('div');
  board.className = 'board';
  board.style.width = BOARD_W + 'px';
  board.style.height = BOARD_H + 'px';
  board._rect = { left: 0, top: 0, width: BOARD_W, height: BOARD_H };
  viewport.append(board);
  dom.body.append(viewport);

  const cards = new Map();
  for (const [id, x, y] of BASELINE) {
    const el = dom.doc.createElement('section');
    el.className = 'fx-card';
    el.dataset.fxKey = id;
    el.dataset.kind = 'gain';
    el.dataset.pinned = 'false';
    el.dataset.collapsed = 'false';
    el.style.left = x + 'px';
    el.style.top = y + 'px';
    el.style.width = CARD_W + 'px';
    el.style.height = CARD_H + 'px';
    el.style.setProperty('--fx-base-height', CARD_H + 'px');
    const title = dom.doc.createElement('div');
    title.className = 'fx-title';
    const strong = dom.doc.createElement('strong');
    strong.textContent = id;
    title.append(strong);
    el.append(title);
    board.append(el);
    cards.set(id, { el, title, strong });
  }

  const layout = canvasLayout('pointer-loss');
  const history = [], actions = [];
  const frames = canvasFrames({
    viewport, board, zh: false, layout,
    recordLayout: (...args) => history.push(args),
    grow: () => {}, change: () => {}, menu: () => {}, focus: () => {},
    editable: () => true,
    action: (op, keys, args) => actions.push([op, keys, args]),
    selectionChanged: () => {}, zoom: () => {},
    navigation: { mode: 'standard', guides },
    onTemplate: () => {}, dialog: { close() {} },
    channelHandles: () => [], channelPositions: new Map(),
    visual: { bends: new Map() }, reroutes: () => []
  });
  frames.refresh();

  // Gesture drivers. The board rect is the origin and the scale is 1, so
  // client pixels are world pixels. Every move pumps the production
  // requestAnimationFrame queue the way a real frame does.
  const point = id => {
    const row = BASELINE.find(entry => entry[0] === id);
    return { x: row[1] + CARD_W / 2, y: row[2] + 10 };
  };
  const fx = {
    dom, winListeners, blurWindow, viewport, board, cards, layout, history, actions, frames,
    el: id => cards.get(id).el,
    title: id => cards.get(id).title,
    strong: id => cards.get(id).strong,
    layer: () => board.querySelector('.fx-guides'),
    marquee: () => board.querySelector('.fx-marquee'),
    outline: () => board.querySelector('.fx-selection-bounds'),
    handle: dir => board.querySelector('.fx-size-handle[data-resize="' + dir + '"]'),
    positions: () => Object.fromEntries(BASELINE.map(([id]) => [id, frames.positions([id])[0]])),
    selected: () => [...frames.selected()].sort(),
    storage: () => dom.localStorage.getItem(SLOT),
    // Press the title of a card: production captures closest('.fx-title').
    press(id, overrides = {}) {
      const at = point(id);
      return fire(cards.get(id).strong, 'pointerdown',
        { clientX: at.x, clientY: at.y, button: 0, buttons: 1, ...overrides });
    },
    down(target, x, y, overrides = {}) {
      return fire(target, 'pointerdown', { clientX: x, clientY: y, button: 0, buttons: 1, ...overrides });
    },
    move(target, x, y, pointerId = 1) {
      fire(target, 'pointermove', { clientX: x, clientY: y, pointerId });
      dom.pumpFrames();
    },
    moveBy(id, dx, dy, pointerId = 1) {
      const at = point(id);
      fx.move(cards.get(id).strong, at.x + dx, at.y + dy, pointerId);
    },
    up(target, x, y, pointerId = 1) {
      fire(target, 'pointerup', { clientX: x, clientY: y, pointerId, button: 0, buttons: 0 });
      dom.pumpFrames();
    },
    upBy(id, dx, dy, pointerId = 1) {
      const at = point(id);
      fx.up(cards.get(id).strong, at.x + dx, at.y + dy, pointerId);
    },
    // pointercancel at the capture target; the shim bubbles it to the viewport
    // listener exactly like a real cancel reaching an ancestor listener.
    cancel(id, pointerId = 1) {
      fire(cards.get(id).strong, 'pointercancel', { pointerId });
      dom.pumpFrames();
    },
    // Capture loss the way the upstream harness and Chromium deliver it: the
    // capture is released and lostpointercapture fires at the capture target.
    // The shim dispatches with capture/bubble phases, so the event reaches the
    // viewport listener like a real ancestor listener.
    loseCapture(id, pointerId = 1) {
      const title = cards.get(id).title;
      title.releasePointerCapture(pointerId);
      fire(title, 'lostpointercapture', { pointerId });
      dom.pumpFrames();
    },
    // The same production handler, addressed directly at the viewport: the
    // dispatch variant that holds even if a real browser does not bubble
    // lostpointercapture from a descendant capture target.
    loseCaptureAtViewport(pointerId = 1) {
      fire(viewport, 'lostpointercapture', { pointerId });
      dom.pumpFrames();
    }
  };

  // Explicit fixture preconditions · 真实 fixture 前置：the real modules are
  // mounted, every card is registered at its baseline geometry, and no state,
  // history, persistence, capture or residue exists before a gate gesture.
  // A failure here fails the gate loudly; nothing is skipped.
  assert.equal(frames.busy(), false, 'fixture: no gesture runs at boot');
  assert.deepEqual(fx.positions(), BASE_POSITIONS, 'fixture: every card sits at its baseline');
  assert.equal(fx.storage(), null, 'fixture: the keyed layout never persists before a commit');
  assert.equal(history.length, 0, 'fixture: no layout history at boot');
  assert.equal(actions.length, 0, 'fixture: no canvas command at boot');
  assert.equal(fx.layer().hidden, true, 'fixture: the guide layer starts hidden');
  assert.equal(fx.layer().childNodes.length, 0, 'fixture: no guide element at boot');
  assert.equal(fx.marquee().hidden, true, 'fixture: the marquee starts hidden');
  assert.equal(fx.outline().hidden, true, 'fixture: the selection outline starts hidden');
  assert.equal(fx.outline().querySelectorAll('.fx-size-handle').length, 8, 'fixture: the selection carries eight resize handles');
  for (const [id, { el, title, strong }] of cards) {
    for (const node of [el, title, strong]) {
      assert.equal(node.hasPointerCapture(1), false, 'fixture: no capture on ' + id);
    }
  }
  assert.equal(viewport.hasPointerCapture(1), false, 'fixture: no capture on the viewport');
  assert.equal(winListeners.get('blur')?.length, 1, 'fixture: production registers exactly one window blur listener');
  assert.equal(frames.selected().length, 0, 'fixture: nothing is selected at boot');
  return fx;
}

// ---------------------------------------------------------------------------
// Invariant assertions · 严格不变量
// ---------------------------------------------------------------------------
// assertClean is the whole promise of a lost gesture: no drag state, no
// capture, no guide, no marquee, no active handle, every card back at the
// baseline, and no model, history, persistence or command residue.
function assertClean(fx, context, expected = BASE_POSITIONS) {
  assert.equal(fx.frames.busy(), false, context + ': the gesture state is cleared');
  for (const [id, { el, title }] of fx.cards) {
    assert.equal(title.hasPointerCapture(1), false, context + ': no stale capture on ' + id);
    assert.equal(el.hasPointerCapture(1), false, context + ': no stale capture on the ' + id + ' card');
  }
  assert.equal(fx.viewport.hasPointerCapture(1), false, context + ': no stale capture on the viewport');
  assert.equal(fx.layer().hidden, true, context + ': the guide layer is hidden');
  assert.equal(fx.layer().childNodes.length, 0, context + ': no guide element survives the gesture');
  assert.equal(fx.marquee().hidden, true, context + ': the marquee is hidden');
  assert.equal(fx.marquee().dataset.mode, undefined, context + ': the marquee mode is removed');
  assert.equal(fx.board.querySelectorAll('.fx-size-handle.active').length, 0,
    context + ': no resize handle keeps the active class');
  assert.deepEqual(fx.positions(), expected, context + ': every card is back at its expected position');
  assert.equal(fx.history.length, 0, context + ': a cancelled gesture records no layout history');
  assert.equal(fx.layout.points.size, 0, context + ': no automatic lane point survives the gesture');
  assert.equal(fx.storage(), null, context + ': the keyed layout never persists a cancelled gesture');
  assert.equal(fx.actions.length, 0, context + ': no canvas command was dispatched');
}

// A committed plain move is exactly one reversible journal entry, persisted
// once through the real keyed layout. Undo and redo travel the real journal.
function assertCommitOnce(fx, id, expected, context) {
  assert.equal(fx.history.length, 1, context + ': a committed move records exactly one entry');
  const [layout, before, after] = fx.history[0];
  assert.deepEqual(fx.positions()[id], expected, context + ': the card sits at the committed position');
  assert.equal(fx.el(id).style.left, expected.x + 'px', context + ': the committed position reaches the DOM');
  assert.ok(layout.points.get(id), context + ': the commit stores the moved position');
  const stored = JSON.parse(fx.storage());
  assert.ok(Array.isArray(stored.points) && stored.points.some(row => row[0] === id),
    context + ': the commit persists to the keyed layout');
  assert.equal(fx.actions.length, 0, context + ': a position commit is not a canvas command');
  layout.restore(before);
  assert.deepEqual(layout.points.get(id), BASE_POSITIONS[id],
    context + ': undo restores the pre-gesture position');
  layout.restore(after);
  assert.deepEqual(layout.points.get(id), expected, context + ': redo replays the commit');
  layout.restore(before);
  const restored = JSON.parse(fx.storage());
  assert.ok(Array.isArray(restored.points),
    context + ': the keyed layout stays valid JSON through the round trip');
}

// Every scenario runs on its own fixture: a committed move leaves the keyed
// layout and the lane points behind, so a scenario that commits never shares
// a fixture with a later clean-state assertion.
function withFixture(run, options) {
  const fx = nodeFixture(options);
  try { return run(fx); }
  finally { fx.frames.dispose(); fx.dom.uninstall(); }
}

// ---------------------------------------------------------------------------
// Gate 1 · capture loss mid-drag · 中途丢失 capture
// ---------------------------------------------------------------------------
// Upstream: "cancels an active drag when the element loses pointer capture"
// (drag state cleared, no drag end, one final cleanup) and Studio's restore
// contract. Both dispatch variants of lostpointercapture must clear every
// residue, keep the pre-press selection and leave the next drag fully usable.
export function captureLossNodeChecks() {
  withFixture(fx => {
    fx.frames.select(['ptr/n1']);
    fx.press('ptr/n2');
    assert.equal(fx.frames.busy(), true, 'capture: the press starts a captured drag');
    assert.equal(fx.title('ptr/n2').hasPointerCapture(1), true, 'capture: production captures the title');
    fx.moveBy('ptr/n2', GUIDE_MOVE.dx, GUIDE_MOVE.dy);
    assert.deepEqual(fx.positions()['ptr/n2'], { x: 740, y: 100 }, 'capture: the drag moves the card onto the snap alignment');
    assert.equal(fx.layer().hidden, false, 'capture: the snap shows real guides mid-drag');
    assert.ok(fx.layer().childNodes.length > 0, 'capture: the guide layer carries elements mid-drag');

    // Loss variant 1: released and fired at the capture target, bubbling like
    // a real event reaching the viewport listener.
    fx.loseCapture('ptr/n2');
    assertClean(fx, 'capture (at the target)');
    assert.deepEqual(fx.positions()['ptr/n2'], BASE_POSITIONS['ptr/n2'], 'capture (at the target): the card returns home');
    assert.equal(fx.el('ptr/n2').style.left, '420px', 'capture (at the target): the restored position reaches the DOM');
    assert.deepEqual(fx.selected(), ['ptr/n1'], 'capture (at the target): the pre-press selection is restored');

    // A stray pointerup after the loss must be inert: no second finish, no
    // commit, no state change (upstream "reports a stray pointerup" family).
    fx.upBy('ptr/n2', GUIDE_MOVE.dx, GUIDE_MOVE.dy);
    assertClean(fx, 'capture (stray release)');
    assert.equal(fx.frames.busy(), false, 'capture (stray release): still idle');

    // Loss variant 2: the same production handler addressed directly at the
    // viewport. This variant holds even if a real browser does not bubble
    // lostpointercapture from a descendant capture target.
    fx.press('ptr/n2');
    fx.moveBy('ptr/n2', GUIDE_MOVE.dx, GUIDE_MOVE.dy);
    fx.loseCaptureAtViewport();
    assertClean(fx, 'capture (at the viewport)');
    assert.deepEqual(fx.selected(), ['ptr/n1'], 'capture (at the viewport): the pre-press selection is restored');

    // Continuity · 下一次仍可正常操作：the next real drag commits exactly once
    // and travels the journal in both directions.
    fx.press('ptr/n2');
    fx.moveBy('ptr/n2', 60, 20);
    fx.upBy('ptr/n2', 60, 20);
    assertCommitOnce(fx, 'ptr/n2', { x: 480, y: 120 }, 'capture continuity');
  });
}

// ---------------------------------------------------------------------------
// Gate 2 · pointercancel across every drag kind · 四种拖拽的 pointercancel
// ---------------------------------------------------------------------------
// Card move, press-then-cancel, marquee and selection sizing all cancel
// through the same finish(true) path; each kind also leaves its own residue
// (guides, marquee mode, active handle) that must be cleared, and none may
// record history, persist, or dispatch a command.
export function pointercancelNodeChecks() {
  // a) A snapped card move cancels with its guides on screen.
  withFixture(fx => {
    fx.press('ptr/n2');
    fx.moveBy('ptr/n2', GUIDE_MOVE.dx, GUIDE_MOVE.dy);
    assert.deepEqual(fx.positions()['ptr/n2'], { x: 740, y: 100 }, 'cancel (move): the drag moves the card');
    assert.ok(fx.layer().childNodes.length > 0, 'cancel (move): guides are on screen before the cancel');
    fx.cancel('ptr/n2');
    assertClean(fx, 'cancel (move)');
    assert.equal(fx.el('ptr/n2').style.left, '420px', 'cancel (move): the restored position reaches the DOM');
    assert.deepEqual(fx.selected(), [], 'cancel (move): the press selection is dropped back to empty');
  });
  // b) Upstream "cancel while pressed drops the click": a press that never
  // moved still restores the pre-press selection and records nothing.
  withFixture(fx => {
    fx.frames.select(['ptr/n1']);
    fx.press('ptr/n3');
    assert.deepEqual(fx.selected(), ['ptr/n3'], 'cancel (press): the press selects the card');
    fx.cancel('ptr/n3');
    assertClean(fx, 'cancel (press)');
    assert.deepEqual(fx.selected(), ['ptr/n1'], 'cancel (press): the pre-press selection is restored');
  });
  // c) Upstream "cancel discards the rectangle and the selection change":
  // the marquee dies with the gesture and a later box still selects.
  withFixture(fx => {
    fx.down(fx.board, 50, 50);
    assert.equal(fx.frames.busy(), true, 'cancel (box): the empty press starts a box drag');
    assert.equal(fx.viewport.hasPointerCapture(1), true, 'cancel (box): the viewport captures the box');
    fx.move(fx.viewport, 1000, 300);
    assert.equal(fx.marquee().hidden, false, 'cancel (box): the marquee is on screen mid-drag');
    assert.deepEqual(fx.selected(), ['ptr/n1', 'ptr/n2', 'ptr/n3'], 'cancel (box): the live selection covers the rectangle');
    fire(fx.viewport, 'pointercancel', { pointerId: 1 });
    fx.dom.pumpFrames();
    assertClean(fx, 'cancel (box)');
    assert.deepEqual(fx.selected(), [], 'cancel (box): the selection change is discarded');
    // Continuity: a narrower box still selects on release.
    fx.down(fx.board, 50, 50);
    fx.move(fx.viewport, 680, 300);
    fx.up(fx.viewport, 680, 300);
    assert.deepEqual(fx.selected(), ['ptr/n1', 'ptr/n2'], 'cancel (box) continuity: the later box selects the enclosed cards');
    assert.equal(fx.marquee().hidden, true, 'cancel (box) continuity: the marquee is hidden after the release');
    assert.equal(fx.marquee().dataset.mode, undefined, 'cancel (box) continuity: no mode survives');
    assert.equal(fx.history.length, 0, 'cancel (box) continuity: a selection is not layout history');
    assert.equal(fx.storage(), null, 'cancel (box) continuity: a selection never persists through the layout');
    assert.equal(fx.actions.length, 0, 'cancel (box) continuity: no command was dispatched');
  });
  // d) Selection sizing cancels through sizeFinish(true): the boxes return,
  // the previous selection returns and the handle loses the active class.
  withFixture(fx => {
    fx.frames.select(['ptr/n1', 'ptr/n3']);
    assert.equal(fx.outline().hidden, false, 'cancel (size): the outline shows for two cards');
    const grip = fx.handle('SE');
    assert.ok(grip, 'cancel (size): the selection carries a south-east handle');
    fx.down(grip, 600, 400);
    assert.equal(fx.frames.busy(), true, 'cancel (size): the handle press starts a size drag');
    assert.equal(fx.frames.sizing(), true, 'cancel (size): the drag is a size drag');
    assert.equal(fx.viewport.hasPointerCapture(1), true, 'cancel (size): the viewport captures the size drag');
    assert.equal(grip.classList.contains('active'), true, 'cancel (size): the handle is active mid-drag');
    fx.move(fx.viewport, 640, 440);
    const widths = () => ['ptr/n1', 'ptr/n3'].map(id => fx.el(id).style.width);
    assert.ok(widths().some(w => w !== CARD_W + 'px'), 'cancel (size): the selection resizes mid-drag');
    fire(fx.viewport, 'pointercancel', { pointerId: 1 });
    fx.dom.pumpFrames();
    assertClean(fx, 'cancel (size)');
    assert.deepEqual(widths(), [CARD_W + 'px', CARD_W + 'px'], 'cancel (size): both cards return to the baseline size');
    assert.deepEqual(fx.selected(), ['ptr/n1', 'ptr/n3'], 'cancel (size): the previous selection is restored');
    // Continuity: the same handle now commits one reversible entry.
    fx.down(grip, 600, 400);
    fx.move(fx.viewport, 640, 440);
    fx.up(fx.viewport, 640, 440);
    assert.equal(fx.history.length, 1, 'cancel (size) continuity: the committed resize records one entry');
    const [layout, before] = fx.history[0];
    assert.ok(['ptr/n1', 'ptr/n3'].some(id => fx.frames.sizeOf(id)),
      'cancel (size) continuity: the committed size reaches the layout');
    assert.ok(fx.storage() !== null, 'cancel (size) continuity: the commit persists');
    assert.equal(fx.actions.length, 0, 'cancel (size) continuity: a resize is not a canvas command');
    layout.restore(before);
    assert.ok(!['ptr/n1', 'ptr/n3'].some(id => fx.frames.sizeOf(id)),
      'cancel (size) continuity: undo removes the committed size');
  });
  // e) The Alt duplicate preview cancels without dispatching the command.
  withFixture(fx => {
    fx.press('ptr/n2', { altKey: true });
    assert.equal(fx.frames.busy(), true, 'cancel (duplicate): the Alt press starts a duplicate drag');
    fx.moveBy('ptr/n2', GUIDE_MOVE.dx, GUIDE_MOVE.dy);
    assert.equal(fx.marquee().hidden, false, 'cancel (duplicate): the duplicate preview is on screen');
    assert.equal(fx.marquee().dataset.mode, 'copy', 'cancel (duplicate): the preview carries the copy mode');
    assert.deepEqual(fx.positions()['ptr/n2'], BASE_POSITIONS['ptr/n2'], 'cancel (duplicate): the card itself never moves');
    fx.cancel('ptr/n2');
    assertClean(fx, 'cancel (duplicate)');
    assert.equal(fx.marquee().dataset.mode, undefined, 'cancel (duplicate): the copy mode is removed');
    // Continuity: a plain move still commits once afterwards.
    fx.press('ptr/n2');
    fx.moveBy('ptr/n2', 60, 20);
    fx.upBy('ptr/n2', 60, 20);
    assertCommitOnce(fx, 'ptr/n2', { x: 480, y: 120 }, 'cancel (duplicate) continuity');
  });
}

// ---------------------------------------------------------------------------
// Gate 3 · window blur mid-gesture · 失焦取消
// ---------------------------------------------------------------------------
// The production blur listener is the real window registration captured by
// the fixture registry. Blur must cancel like any other lost pointer, be a
// no-op while idle, and leave a later drag fully usable.
export function blurNodeChecks() {
  withFixture(fx => {
    fx.press('ptr/n2');
    fx.moveBy('ptr/n2', GUIDE_MOVE.dx, GUIDE_MOVE.dy);
    assert.ok(fx.layer().childNodes.length > 0, 'blur (move): guides are on screen before the blur');
    fx.blurWindow();
    assertClean(fx, 'blur (move)');
    assert.deepEqual(fx.selected(), [], 'blur (move): the press selection is dropped');
    // Blur while idle is a no-op: no throw, no state change.
    fx.blurWindow();
    assertClean(fx, 'blur (idle)');
    assert.equal(fx.frames.busy(), false, 'blur (idle): still idle');
    // A pointerup after the blur must be inert.
    fx.upBy('ptr/n2', GUIDE_MOVE.dx, GUIDE_MOVE.dy);
    assertClean(fx, 'blur (stray release)');
    // Continuity.
    fx.press('ptr/n2');
    fx.moveBy('ptr/n2', 60, 20);
    fx.upBy('ptr/n2', 60, 20);
    assertCommitOnce(fx, 'ptr/n2', { x: 480, y: 120 }, 'blur continuity');
  });
  withFixture(fx => {
    fx.down(fx.board, 50, 50);
    fx.move(fx.viewport, 1000, 300);
    assert.equal(fx.marquee().hidden, false, 'blur (box): the marquee is on screen before the blur');
    assert.deepEqual(fx.selected(), ['ptr/n1', 'ptr/n2', 'ptr/n3'], 'blur (box): the live selection covers the rectangle');
    fx.blurWindow();
    assertClean(fx, 'blur (box)');
    assert.deepEqual(fx.selected(), [], 'blur (box): the selection change is discarded');
    assert.equal(fx.marquee().dataset.mode, undefined, 'blur (box): no mode survives');
  });
  withFixture(fx => {
    fx.frames.select(['ptr/n1', 'ptr/n3']);
    const grip = fx.handle('SE');
    fx.down(grip, 600, 400);
    fx.move(fx.viewport, 640, 440);
    assert.ok(['ptr/n1', 'ptr/n3'].some(id => fx.el(id).style.width !== CARD_W + 'px'),
      'blur (size): the selection resizes before the blur');
    fx.blurWindow();
    assertClean(fx, 'blur (size)');
    assert.deepEqual(['ptr/n1', 'ptr/n3'].map(id => fx.el(id).style.width), [CARD_W + 'px', CARD_W + 'px'],
      'blur (size): both cards return to the baseline size');
    assert.deepEqual(fx.selected(), ['ptr/n1', 'ptr/n3'], 'blur (size): the previous selection is restored');
    assert.equal(grip.classList.contains('active'), false, 'blur (size): the handle loses the active class');
  });
}

// ---------------------------------------------------------------------------
// Gate 4 · drift threshold · 漂移阈值
// ---------------------------------------------------------------------------
// Upstream: "forwards movement within the drift threshold to onDrag" and
// "drag past the drift threshold selects and moves the node". Studio moves
// nothing below the 4 px screen-pixel drift and commits above it; a cancelled
// sub-threshold gesture records nothing.
//
// This gate runs with the equal-gap guides off. With three cards parked at
// equal gaps, any small move is legitimately snapped back into the slot by
// the spacing solver (a 5 px pull on n2 returns it to 420 with two gap
// guides), which would make a sub-threshold and a just-over-threshold move
// indistinguishable by position. The guides stay on in the other gates,
// where the snap material is the point; the threshold itself is independent
// of the snap scene.
export function driftThresholdNodeChecks() {
  withFixture(fx => {
    fx.press('ptr/n2');
    fx.moveBy('ptr/n2', 2, 1);
    assert.deepEqual(fx.positions()['ptr/n2'], BASE_POSITIONS['ptr/n2'], 'drift: a 2 px nudge does not move the card');
    assert.equal(fx.frames.busy(), true, 'drift: the press still owns the gesture');
    fx.upBy('ptr/n2', 2, 1);
    assert.equal(fx.frames.busy(), false, 'drift: the release ends the gesture');
    assert.deepEqual(fx.positions()['ptr/n2'], BASE_POSITIONS['ptr/n2'], 'drift: a sub-threshold drag changes nothing');
    assert.equal(fx.history.length, 0, 'drift: a sub-threshold drag records no history');
    assert.equal(fx.layout.points.size, 0, 'drift: a sub-threshold drag stores no lane point');
    assert.equal(fx.storage(), null, 'drift: a sub-threshold drag never persists');
    assert.equal(fx.actions.length, 0, 'drift: a sub-threshold drag dispatches nothing');
    assert.deepEqual(fx.selected(), ['ptr/n2'], 'drift: the press selection survives a plain click');
  }, { guides: false });
  withFixture(fx => {
    fx.press('ptr/n2');
    fx.moveBy('ptr/n2', 5, 0);
    assert.deepEqual(fx.positions()['ptr/n2'], { x: 425, y: 100 }, 'drift: a 5 px move passes the threshold');
    fx.upBy('ptr/n2', 5, 0);
    assertCommitOnce(fx, 'ptr/n2', { x: 425, y: 100 }, 'drift (committed)');
  }, { guides: false });
  withFixture(fx => {
    fx.press('ptr/n3');
    fx.moveBy('ptr/n3', 2, 0);
    fx.cancel('ptr/n3');
    assertClean(fx, 'drift (cancel)');
    assert.deepEqual(fx.selected(), [], 'drift (cancel): the press selection is dropped');
  }, { guides: false });
  withFixture(fx => {
    fx.press('ptr/n3');
    fx.moveBy('ptr/n3', 2, 0);
    fx.blurWindow();
    assertClean(fx, 'drift (blur)');
    assert.deepEqual(fx.selected(), [], 'drift (blur): the press selection is dropped');
  }, { guides: false });
}

// ---------------------------------------------------------------------------
// Gate 5 · foreign pointer isolation · 异体指针隔离
// ---------------------------------------------------------------------------
// Upstream: "ignores lost capture for a different pointer". A second pointer
// may not start, move, cancel or lose-capture the running gesture; the
// original pointer completes normally.
export function foreignPointerNodeChecks() {
  withFixture(fx => {
    fx.press('ptr/n2');
    assert.equal(fx.title('ptr/n2').hasPointerCapture(1), true, 'foreign: the first pointer owns the capture');
    // A second press during the drag may not start a competing gesture.
    fx.down(fx.strong('ptr/n3'), 846, 110, { pointerId: 2 });
    assert.equal(fx.strong('ptr/n3').closest('.fx-title').hasPointerCapture(2), false,
      'foreign: the second press captures nothing');
    assert.equal(fx.frames.busy(), true, 'foreign: the first gesture keeps running');
    assert.deepEqual(fx.selected(), ['ptr/n2'], 'foreign: the second press changes no selection');
    // Movement from the foreign pointer is inert.
    fx.move(fx.strong('ptr/n3'), 900, 150, 2);
    assert.deepEqual(fx.positions()['ptr/n2'], BASE_POSITIONS['ptr/n2'], 'foreign: foreign movement moves nothing');
    // Lost capture and cancel from the foreign pointer are inert.
    fire(fx.strong('ptr/n3'), 'lostpointercapture', { pointerId: 2 });
    fx.dom.pumpFrames();
    assert.equal(fx.frames.busy(), true, 'foreign: a foreign lostpointercapture keeps the gesture');
    fire(fx.strong('ptr/n3'), 'pointercancel', { pointerId: 2 });
    fx.dom.pumpFrames();
    assert.equal(fx.frames.busy(), true, 'foreign: a foreign pointercancel keeps the gesture');
    // The original pointer completes and commits normally.
    fx.moveBy('ptr/n2', 60, 20);
    assert.deepEqual(fx.positions()['ptr/n2'], { x: 480, y: 120 }, 'foreign: the first pointer still drives the card');
    fx.upBy('ptr/n2', 60, 20);
    assertCommitOnce(fx, 'ptr/n2', { x: 480, y: 120 }, 'foreign (committed)');
    assert.deepEqual(fx.positions()['ptr/n1'], BASE_POSITIONS['ptr/n1'], 'foreign: untouched cards stay home');
    assert.deepEqual(fx.positions()['ptr/n3'], BASE_POSITIONS['ptr/n3'], 'foreign: untouched cards stay home');
  });
}

export const nodeGates = [
  captureLossNodeChecks,
  pointercancelNodeChecks,
  blurNodeChecks,
  driftThresholdNodeChecks,
  foreignPointerNodeChecks
];

// Run every pure-Node gate. Failures are collected, reported and rethrown -
// nothing is skipped or swallowed. Returns the per-gate results.
export function pointerLossNodeChecks() {
  const results = [];
  for (const gate of nodeGates) {
    try {
      gate();
      results.push({ name: gate.name, status: 'passed' });
      console.log('passed  ' + gate.name);
    } catch (error) {
      results.push({ name: gate.name, status: 'failed', error });
      console.error('failed  ' + gate.name + '\n' + (error?.stack ?? error));
    }
  }
  const failed = results.filter(result => result.status === 'failed');
  if (failed.length) {
    throw new Error(failed.length + ' of ' + results.length +
      ' pointer-loss gates failed: ' + failed.map(result => result.name).join(', '));
  }
  return results;
}

const invokedDirectly = process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href;
if (invokedDirectly) {
  console.log('canvas pointer-loss checks · Node ' + process.version +
    ' · synthetic DOM, no browser, no device, no real host');
  try {
    const results = pointerLossNodeChecks();
    console.log('pointer-loss node gates: ' + results.length + ' passed, 0 failed');
  } catch (error) {
    console.error(error.message);
    process.exitCode = 1;
  }
}

// ---------------------------------------------------------------------------
// Browser gates · 浏览器 gate — exported, NOT RUN in this workspace
// ---------------------------------------------------------------------------
// 本文件内的浏览器 gate 已按 runner 约定导出,但本环境未启动浏览器、未运行、
// 不作任何通过声明;真实软件 headless gate 留给 Windows 主流程在资源空闲后
// 统筹执行。No browser was started, compiled or installed for this module.
//
// Runner integration hook (added by the integrator, following the existing
// --*-only convention of tests/desktop/browser.mjs and the
// docs/comfy-next-browser-acceptance.md pattern):
//   import { pointerLossChecks } from './pointer_loss_checks.mjs';
//   if (process.argv.includes('--pointer-loss-only')) return pointerLossChecks(create);
//   // and inside the !record-only block, after the other canvas checks:
//   await pointerLossChecks(create);
// No production module, no shared browser fixture and no existing check is
// modified by this work.
//
// These gates gesture on the live synthetic host (stopped engine, synthetic
// devices, every non-origin request aborted) with real mouse input, and they
// answer the one contract the Node harness cannot: whether real Chromium
// delivers lostpointercapture from a descendant capture target to the
// viewport listener. pointerLossCaptureChecks carries the discriminating
// experiment - a real capture steal through setPointerCapture. If the restore
// assertion fails there while the synthetic-dispatch sub-check passes, the
// viewport-only listener is dead for card drags in that browser: record it as
// a product defect with this gate as the minimal repro (a lost drag then
// commits on the stray pointerup instead of restoring). The Node contract
// (restore, no history, no persistence) is the expected acceptance, matching
// docs/canvas-parity-audit.md and the upstream gesture scenarios cited above.

const cardSel = id => '.fx-card[data-fx-key$="/' + id + '"]';
const FIXTURE_CHAIN = ['n1>n2:0', 'n2>n3:0', 'n3>out:0', 'src>n1:0'];

const cardRect = (page, sel) => page.locator(sel).evaluate(el =>
  ({ x: el.offsetLeft, y: el.offsetTop, w: el.offsetWidth, h: el.offsetHeight }));

const center = async el => {
  const r = await el.boundingBox();
  assert.ok(r, 'element has no box');
  return { x: r.x + r.width / 2, y: r.y + r.height / 2 };
};

const edges = page => page.locator('.fx-arc').evaluateAll(rows =>
  rows.map(r => [r.dataset.scope, r.dataset.from, r.dataset.to, r.dataset.port]).sort());

// Keep keyboard undo scoped to the canvas even when a toolbar button has focus.
const travel = async (page, get, k) => {
  await get('.viewport').focus();
  await page.keyboard.press(k);
};

// The residue probes every lost gesture must leave behind: no guide element,
// no visible marquee, no active resize handle, no drag state.
const assertNoCanvasResidue = async (page, context) => {
  assert.equal(await page.locator('.fx-guides > *').count(), 0, context + ': no guide element survives');
  assert.equal(await page.locator('.fx-guides[hidden]').count(), 1, context + ': the guide layer is hidden');
  assert.equal(await page.locator('.fx-marquee:not([hidden])').count(), 0, context + ': no marquee survives');
  assert.equal(await page.locator('.fx-size-handle.active').count(), 0, context + ': no resize handle keeps the active class');
};

// Explicit fixture · 真实 fixture 前置: the graph view, the workflow-inserted
// chain and its exact wiring exist before any gate gesture. Every gate gets a
// fresh page (pointerLossChecks creates one per gate), so no scene pin is
// needed; history invariance is asserted relative to the pre-gesture state.
async function browserBaseline(page) {
  const get = s => page.locator(s), key = k => page.keyboard.press(k);
  await get('[data-action="graph"]').first().click();
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false') await get('#graph-link').click();
  await key('Escape');
  for (const kind of ['gain', 'gain', 'mix']) {
    await get('.graph-route [data-action=workflow]').click();
    await get('.patch-menu [data-patch="' + kind + '"]').click();
  }
  await get('[data-action="fit"]').first().click();
  await get('.viewport').focus();
  for (const id of ['n1', 'n2', 'n3']) assert.equal(await get(cardSel(id)).count(), 1, 'the fixture chain carries ' + id + ' exactly once');
  assert.equal(await get(cardSel('n3')).getAttribute('data-kind'), 'mix', 'the fixture chain kinds are exact');
  assert.deepEqual((await edges(page)).map(e => e[1] + '>' + e[2] + ':' + e[3]).sort(), FIXTURE_CHAIN,
    'the fixture chain is wired as inserted');
  return { get, key };
}

// One real captured drag, interrupted mid-gesture, then a stray release and a
// clean committing drag. shared by the three gates below; each passes its own
// interruption.
async function dragThenInterrupt(page, get, interrupt, context) {
  const sel = cardSel('n2');
  const rect = () => cardRect(page, sel);
  const undo = get('[data-action="undo"]');
  const start = await center(page.locator(sel + ' .fx-title strong').first());
  const r0 = await rect();
  const undoState = await undo.isDisabled();
  await page.mouse.move(start.x, start.y);
  await page.mouse.down();
  await page.mouse.move(start.x + 40, start.y + 12, { steps: 4 });
  // The production toolbox retires during a running drag: this is the live
  // drag signal, independent of any snap the equal-gap guides may apply.
  assert.ok(await get('.fx-toolbox').isHidden(), context + ': the drag is live mid-gesture');
  await interrupt(page, sel);
  await page.mouse.up();
  assert.deepEqual(await rect(), r0, context + ': the card returns to its pre-gesture position');
  assert.equal(await undo.isDisabled(), undoState, context + ': the interruption records no history');
  await assertNoCanvasResidue(page, context);
  // Continuity · 下一次仍可正常操作：the next real drag commits once and
  // travels the journal back.
  await page.mouse.move(start.x, start.y);
  await page.mouse.down();
  await page.mouse.move(start.x + 40, start.y + 20, { steps: 5 });
  await page.mouse.up();
  const moved = await rect();
  assert.ok(moved.x - r0.x > 10 && moved.y - r0.y > 5, context + ': the later move committed');
  assert.ok(await undo.isEnabled(), context + ': the commit is undoable');
  await travel(page, get, 'Control+z');
  assert.deepEqual(await rect(), r0, context + ': undo restores the position');
  await page.keyboard.press('Escape');
  return { r0, undoState };
}

// Gate B1 · real capture loss. The steal is the experiment: another element
// takes the pointer for real, so Chromium fires lostpointercapture on the
// captured title. The assertion is the outcome (restore, no commit), which is
// correct only if that event reaches the viewport listener. The synthetic
// dispatch below separates the two contracts: handler reaction (Node-proven)
// versus real browser propagation (only this gate can answer).
export async function pointerLossCaptureChecks(page) {
  const { get } = await browserBaseline(page);
  // Handler-level variant first: a bubbling lostpointercapture at the capture
  // target, exactly what the Node harness dispatches. This sub-check passing
  // while the real steal below fails separates a correct handler from a
  // browser that does not deliver the event to the viewport listener.
  await dragThenInterrupt(page, get, async (p, selector) => {
    await p.evaluate(sel => {
      const el = document.querySelector(sel + ' .fx-title');
      if (!el) throw new Error('the captured title is gone');
      el.dispatchEvent(new PointerEvent('lostpointercapture', { pointerId: 1, bubbles: true }));
    }, selector);
  }, 'capture loss (synthetic dispatch)');
  // Focus stays on the viewport through the whole exchange.
  assert.ok(await page.evaluate(() => !!document.activeElement?.matches?.('.viewport')),
    'capture loss: focus stays on the viewport');
  // The discriminating experiment: a real capture steal. The viewport takes
  // pointer 1 away from the title, so Chromium fires lostpointercapture on
  // the captured title. The restore assertion is correct only if that real
  // event reaches the viewport listener.
  await dragThenInterrupt(page, get, async p => {
    await p.evaluate(() => {
      const el = document.querySelector('.viewport');
      if (!el || typeof el.setPointerCapture !== 'function') throw new Error('no pointer capture API');
      el.setPointerCapture(1);
    });
  }, 'capture loss (real steal)');
}

// Gate B2 · pointercancel mid-drag. A real cancel bubbles to the viewport
// listener; the stray pointerup afterwards must be inert.
export async function pointerLossCancelChecks(page) {
  const { get } = await browserBaseline(page);
  await dragThenInterrupt(page, get, async (p, selector) => {
    await p.evaluate(sel => {
      const el = document.querySelector(sel + ' .fx-title');
      if (!el) throw new Error('the captured title is gone');
      el.dispatchEvent(new PointerEvent('pointercancel', { pointerId: 1, bubbles: true }));
    }, selector);
  }, 'pointercancel');
}

// Gate B3 · window blur mid-drag, dispatched exactly like the reroute gate of
// comfy_next_checks.mjs: a real window switch cancels the captured drag.
export async function pointerLossBlurChecks(page) {
  const { get } = await browserBaseline(page);
  await dragThenInterrupt(page, get, async p => {
    await p.evaluate(() => window.dispatchEvent(new Event('blur')));
  }, 'window blur');
}

// Fresh page per gate, host silence asserted per gate, contexts always closed.
export async function pointerLossChecks(create) {
  for (const gate of [pointerLossCaptureChecks, pointerLossCancelChecks, pointerLossBlurChecks]) {
    const page = await create();
    try {
      await gate(page);
      const traffic = await page.evaluate(() =>
        window.traffic.filter(e => ['mix', 'start', 'record'].includes(e.action)).length);
      assert.equal(traffic, 0, gate.name + ': the pointer-loss gates must not touch the host action channel');
    } finally {
      await page.context().close();
    }
  }
}
