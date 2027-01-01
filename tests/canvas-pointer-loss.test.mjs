// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic counterparts of LGraphCanvas.gesture.test.ts (ComfyUI_frontend
// f139c90). A cancelled Studio edit restores the previous layout and writes no
// history. Upstream can retain the delta on an explicit canvas cancellation.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { canvasFrames, canvasLayout } from '../apps/studio/canvas-frames.mjs';
import { createDom, fire } from './canvas-dom-shim.mjs';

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

function nodeFixture({ guides = true, mode = 'standard' } = {}) {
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
    editable: () => viewport.dataset.tool !== 'hand' && !viewport.classList.contains('panning'),
    action: (op, keys, args) => actions.push([op, keys, args]),
    selectionChanged: () => {}, zoom: () => {},
    navigation: { mode, guides },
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

test('losing the primary button commits the last held FX move even before paint', () => withFixture(fx => {
  const id = 'ptr/n2', title = fx.title(id);
  const down = fx.press(id);
  fx.moveBy(id, GUIDE_MOVE.dx, GUIDE_MOVE.dy);
  assert.equal(title.style.cursor, 'grabbing');
  assert.equal(fx.layer().hidden, false);
  fire(title, 'pointermove', { clientX: down.clientX + 27, clientY: down.clientY + 19, buttons: 3 });
  const hover = { clientX: 800, clientY: 400, button: -1, buttons: 0 };
  fire(title, 'pointermove', { ...hover, pointerId: 2 });
  assert.equal(fx.frames.busy(), true);
  fire(title, 'pointermove', hover);
  assert.equal(fx.frames.busy(), false);
  assert.equal(title.hasPointerCapture(1), false);
  assert.notEqual(title.style.cursor, 'grabbing');
  assert.equal(fx.layer().hidden, true);
  assert.equal(fx.layer().childNodes.length, 0);
  fx.moveBy(id, 60, 50);
  fx.upBy(id, 60, 50);
  assertCommitOnce(fx, id, { x: 447, y: 119 }, 'missed release');
}));

test('hover cannot turn a modified FX click into a drag', () => withFixture(fx => {
  const id = 'ptr/n2';
  fx.frames.select(['ptr/n1', id]);
  fx.press(id, { shiftKey: true });
  fx.moveBy(id, 2, 1);
  fire(fx.title(id), 'pointermove', { clientX: 800, clientY: 400, button: -1, buttons: 0 });
  assert.deepEqual(fx.selected(), ['ptr/n1']);
  fx.upBy(id, 60, 50);
  assertClean(fx, 'modified click without pointerup');
}));

test('a missed release cannot apply an Alt duplicate preview', () => withFixture(fx => {
  const id = 'ptr/n2';
  fx.press(id, { altKey: true });
  fx.moveBy(id, 60, 50);
  assert.equal(fx.marquee().dataset.mode, 'copy');
  fire(fx.title(id), 'pointermove', { clientX: 800, clientY: 400, button: 0, buttons: 2 });
  fx.upBy(id, 60, 50);
  assertClean(fx, 'missed duplicate drop');
}));

// Mirror ComfyUI selectionResize.spec.ts. Zoom about the held pointer,
// then measure the projected outline in client pixels before the next move.
test('the east selection grip follows zoom mid-drag and commits once', () => withFixture(fx => {
  const ids = ['ptr/n1', 'ptr/n2'];
  fx.frames.select(ids);
  const right = () => {
    const { left, width } = fx.outline().style;
    return fx.board._rect.left + (parseFloat(left) + parseFloat(width)) * fx.board._rect.width / BOARD_W;
  };
  const start = right();
  fx.down(fx.handle('E'), start, 160);
  fx.move(fx.viewport, start + 40, 160);
  assert.equal(right(), start + 40);
  fx.board._rect = { left: -(start + 40), top: -160, width: BOARD_W * 2, height: BOARD_H * 2 };
  fx.frames.reproject();
  assert.equal(right(), start + 40);
  fx.move(fx.viewport, start + 100, 160);
  assert.equal(right(), start + 100);
  fx.up(fx.viewport, start + 100, 160);
  assert.equal(right(), start + 100);
  assert.equal(fx.history.length, 1);
  const [layout, before, after] = fx.history[0];
  const resized = ids.map(id => [layout.points.get(id), fx.frames.sizeOf(id)]);
  assert.ok(resized.every(([, size]) => size[0] > CARD_W));
  layout.restore(before);
  assert.deepEqual(ids.map(id => layout.points.get(id)), ids.map(id => BASE_POSITIONS[id]));
  assert.ok(ids.every(id => !fx.frames.sizeOf(id)));
  layout.restore(after);
  assert.deepEqual(ids.map(id => [layout.points.get(id), fx.frames.sizeOf(id)]), resized);
}));

test('zooming out keeps an off-centre corner grip and Escape restores the layout', () => withFixture(fx => {
  const ids = ['ptr/n1', 'ptr/n2'];
  fx.frames.select(ids);
  const { style } = fx.outline();
  const startX = parseFloat(style.left) + 2, startY = parseFloat(style.top) - 2;
  fx.down(fx.handle('NW'), startX, startY);
  const x = startX - 24, y = startY - 24;
  fx.move(fx.viewport, x, y);
  fx.board._rect = { left: x / 2, top: y / 2, width: BOARD_W / 2, height: BOARD_H / 2 };
  fx.frames.reproject();
  assert.equal(fx.board._rect.left + parseFloat(style.left) / 2, x - 2);
  assert.equal(fx.board._rect.top + parseFloat(style.top) / 2, y + 2);
  fire(fx.viewport, 'keydown', { key: 'Escape' });
  assertClean(fx, 'zoomed resize');
  assert.deepEqual(fx.selected(), ids);
  assert.deepEqual(ids.map(id => fx.el(id).style.width), [CARD_W + 'px', CARD_W + 'px']);
}));

test('the FX body shows a grabbing cursor only beyond click drift and until release', () => withFixture(fx => {
  const card = fx.el('ptr/n2');
  fx.down(card, 526, 144);
  assert.equal(card.hasPointerCapture(1), true);
  fx.move(card, 528, 144);
  assert.notEqual(card.style.cursor, 'grabbing');
  fx.move(card, 556, 164);
  assert.equal(card.style.cursor, 'grabbing');
  fx.up(card, 556, 164);
  assert.notEqual(card.style.cursor, 'grabbing');
  assert.equal(fx.history.length, 1);
}));

test('the FX title releases its grabbing cursor when capture is lost or the drag is cancelled', () => {
  for (const stop of ['loseCapture', 'cancel', 'blurWindow']) withFixture(fx => {
    const id = 'ptr/n2', title = fx.title(id);
    fx.press(id);
    assert.notEqual(title.style.cursor, 'grabbing');
    fx.moveBy(id, 35, 15);
    assert.equal(title.style.cursor, 'grabbing');
    fx[stop](id);
    assert.notEqual(title.style.cursor, 'grabbing');
    assert.equal(fx.history.length, 0);
  });
});

// ---------------------------------------------------------------------------
// Gate 1 · capture loss mid-drag · 中途丢失 capture
// ---------------------------------------------------------------------------
// Upstream: "cancels an active drag when the element loses pointer capture"
// (drag state cleared, no drag end, one final cleanup) and Studio's restore
// contract. Both dispatch variants of lostpointercapture must clear every
// residue, keep the pre-press selection and leave the next drag fully usable.
function captureLossNodeChecks() {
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
function pointercancelNodeChecks() {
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
function blurNodeChecks() {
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
function driftThresholdNodeChecks() {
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
function foreignPointerNodeChecks() {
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

test('Shift-drag on a selected FX card moves the original selection together', () => withFixture(fx => {
  const ids = ['ptr/n1', 'ptr/n2'];
  fx.frames.select(ids);
  const down = fx.press('ptr/n2', { shiftKey: true });
  const end = { clientX: down.clientX + 30, clientY: down.clientY + 15, shiftKey: true };
  fire(fx.title('ptr/n2'), 'pointermove', end);
  fx.dom.pumpFrames();
  fire(fx.title('ptr/n2'), 'pointerup', { ...end, buttons: 0 });
  assert.deepEqual(fx.selected(), ids);
  const moved = {
    'ptr/n1': { x: 128, y: 112 }, 'ptr/n2': { x: 448, y: 112 }, 'ptr/n3': BASE_POSITIONS['ptr/n3']
  };
  assert.deepEqual(fx.positions(), moved, 'Shift snaps the selection as a unit');
  assert.equal(fx.history.length, 1);
  const [[layout, before, after]] = fx.history;
  layout.restore(before);
  fx.frames.refresh();
  assert.deepEqual(fx.positions(), BASE_POSITIONS);
  layout.restore(after);
  fx.frames.refresh();
  assert.deepEqual(fx.positions(), moved);
}, { mode: 'drag', guides: false }));

test('modified FX clicks use the press modifiers and wait for release', () => withFixture(fx => {
  const ids = ['ptr/n1', 'ptr/n2'];
  fx.frames.select(ids);
  for (const key of ['shiftKey', 'ctrlKey', 'metaKey']) {
    fx.press('ptr/n2', { [key]: true });
    assert.deepEqual(fx.selected(), ids);
    fx.upBy('ptr/n2', 3, 2);
    assert.deepEqual(fx.selected(), ['ptr/n1'], key + ' was released before pointerup');
    fx.press('ptr/n2', { [key]: true });
    assert.deepEqual(fx.selected(), ids, 'an unselected card still joins on press');
    fx.upBy('ptr/n2', 0, 0);
  }
  const down = fx.press('ptr/n2');
  fire(fx.title('ptr/n2'), 'pointerup', { clientX: down.clientX, clientY: down.clientY, buttons: 0, shiftKey: true });
  assert.deepEqual(fx.selected(), ['ptr/n2'], 'late Shift leaves a plain click alone');
  assertClean(fx, 'modified clicks');
}));

test('cancel, capture loss and a quick return cannot toggle a selected FX card', () => withFixture(fx => {
  const ids = ['ptr/n1', 'ptr/n2'];
  fx.frames.select(ids);
  fx.press('ptr/n2', { shiftKey: true });
  fx.cancel('ptr/n2');
  fx.upBy('ptr/n2', 0, 0);
  assert.deepEqual(fx.selected(), ids);
  assertClean(fx, 'cancel before drag');

  const down = fx.press('ptr/n2', { shiftKey: true });
  fire(fx.title('ptr/n2'), 'pointermove', { clientX: down.clientX + 4, clientY: down.clientY });
  fx.upBy('ptr/n2', 0, 0);
  assert.deepEqual(fx.selected(), ids, 'the pointer crossed the threshold before the first paint');
  assertClean(fx, 'quick return');

  for (const key of ['shiftKey', 'ctrlKey', 'metaKey']) {
    fx.press('ptr/n2', { [key]: true });
    fx.moveBy('ptr/n2', 4, 0);
    assert.deepEqual(fx.frames.positions(ids), [{ x: 104, y: 100 }, { x: 424, y: 100 }], key);
    fx.loseCapture('ptr/n2');
    fx.upBy('ptr/n2', 4, 0);
    assert.deepEqual(fx.selected(), ids);
    assertClean(fx, 'capture loss after ' + key);
  }
}, { guides: false }));

test('Ctrl and Cmd in Drag navigation do not move selected FX cards', () => withFixture(fx => {
  for (const key of ['ctrlKey', 'metaKey']) {
    fx.frames.select(['ptr/n1', 'ptr/n2']);
    fx.press('ptr/n2', { [key]: true });
    fx.moveBy('ptr/n2', 60, 20);
    fx.upBy('ptr/n2', 60, 20);
    assertClean(fx, key + ' in Drag navigation');
  }
}, { mode: 'drag' }));

// ComfyUI_frontend f139c90 LGraphCanvas._processPrimaryButton (ead97a00):
// Ctrl/Meta in panning (Drag) navigation starts a marquee before target
// dispatch, so a press on a node selects through the rectangle instead of
// moving the node. Upstream gesture.test.ts (308a8d32) pins the same path.
test('Ctrl or Cmd dragging from an FX card in Drag navigation draws a marquee', () => {
  for (const key of ['ctrlKey', 'metaKey']) {
    withFixture(fx => {
      const id = 'ptr/n2', at = { clientX: 526, clientY: 110 };
      fire(fx.title(id), 'pointerdown', { ...at, pointerId: 1, button: 0, buttons: 1, [key]: true });
      assert.deepEqual(fx.selected(), [], key + ' waits for the release to resolve a click');
      fire(fx.title(id), 'pointermove', { clientX: 566, clientY: 130, pointerId: 1, [key]: true });
      fx.dom.pumpFrames();
      assert.equal(fx.marquee().hidden, false, key + ' draws the selection rectangle');
      assert.deepEqual(fx.selected(), [id], key + ' selects the overlapping card');
      assert.deepEqual(fx.positions(), BASE_POSITIONS, key + ' never moves the card');
      fire(fx.title(id), 'pointerup', { clientX: 566, clientY: 130, pointerId: 1, button: 0, buttons: 0, [key]: true });
      fx.dom.pumpFrames();
      assert.deepEqual(fx.selected(), [id]);
      assertClean(fx, key + ' Drag navigation card marquee');
    }, { mode: 'drag' });
  }
});

test('Ctrl or Cmd clicks on FX cards in Drag navigation resolve on release', () => {
  for (const key of ['ctrlKey', 'metaKey']) {
    withFixture(fx => {
      fx.frames.select(['ptr/n1', 'ptr/n2']);
      fx.press('ptr/n2', { [key]: true });
      assert.deepEqual(fx.selected(), ['ptr/n1', 'ptr/n2'], key + ' press keeps the selection until release');
      fire(fx.viewport, 'pointerup', {clientX:526, clientY:110, buttons:0, [key]:true});
      assert.deepEqual(fx.selected(), ['ptr/n1'], key + ' release removes the selected card');
      assertClean(fx, key + ' card click toggle');
    }, { mode: 'drag' });
    withFixture(fx => {
      fx.frames.select(['ptr/n1']);
      fx.press('ptr/n2', { [key]: true });
      assert.deepEqual(fx.selected(), ['ptr/n1'], key + ' press does not add before release');
      fire(fx.title('ptr/n2'), 'pointerup', { clientX: 526, clientY: 110, pointerId: 1, button: 0, buttons: 0, [key]: true });
      fx.dom.pumpFrames();
      assert.deepEqual(fx.selected(), ['ptr/n1', 'ptr/n2'], key + ' release with modifier adds the card');
      assertClean(fx, key + ' unselected card click');
    }, { mode: 'drag' });
  }
});

test('Drag navigation leaves blank pans to the host and clears only on click release', () => withFixture(fx => {
  const initial = ['ptr/n2', 'ptr/n3'], view = fx.viewport;
  fx.frames.select(initial);
  // The host captures in bubble and remains busy through pointerup.
  view.addEventListener('pointerdown', e => {
    assert.equal(e.defaultPrevented, false);
    assert.equal(fx.frames.busy(), false);
    assert.equal(view.hasPointerCapture(e.pointerId), false);
    view.setPointerCapture(e.pointerId);
    view.classList.add('panning');
  });
  let moves = 0;
  view.onpointermove = () => { moves++; };
  view.onlostpointercapture = () => view.classList.remove('panning');
  const release = (x, y) => {
    fx.up(view, x, y);
    assert.equal(view.hasPointerCapture(1), true, 'only the host owns capture');
    view.releasePointerCapture(1);
    fx.loseCaptureAtViewport();
    assert.equal(view.classList.contains('panning'), false);
  };

  fx.down(fx.board, 50, 50);
  assert.deepEqual(fx.selected(), initial, 'no selection flash on press');
  // Cross the threshold and return before a single animation frame.
  fire(view, 'pointermove', { clientX: 54, clientY: 50 });
  fire(view, 'keydown', { key: 'a', ctrlKey: true });
  assert.deepEqual(fx.selected(), initial, 'a pan cannot change the selection via a shortcut');
  fire(view, 'pointermove', { clientX: 50, clientY: 50 });
  assert.equal(moves, 2);
  assert.equal(fx.marquee().hidden, true);
  release(50, 50);
  assert.deepEqual(fx.selected(), initial, 'returning to the press cannot turn a pan into a click');
  fx.down(fx.board, 50, 50);
  release(53, 53);
  assert.deepEqual(fx.selected(), initial, 'release alone can exceed the Euclidean threshold');
  fx.down(fx.board, 1, 50);
  release(-1, 50);
  assert.deepEqual(fx.selected(), initial, 'capture can deliver an outside release within the click drift');
  fx.down(fx.board, 50, 50);
  fx.move(view, 53, 52);
  assert.deepEqual(fx.selected(), initial);
  release(53, 52);
  assert.deepEqual(fx.selected(), []);
  assert.equal(fx.history.length, 0);
  assert.equal(fx.actions.length, 0);
}, { mode: 'drag' }));

test('interrupted and foreign blank gestures cannot clear the Drag selection', () => withFixture(fx => {
  const initial = ['ptr/n2', 'ptr/n3'], view = fx.viewport;
  fx.frames.select(initial);
  for (const type of ['pointercancel', 'lostpointercapture', 'blur', 'Escape']) {
    fx.down(fx.board, 50, 50);
    if (type === 'blur') fx.blurWindow();
    else if (type === 'Escape') fire(view, 'keydown', { key: type });
    else fire(view, type);
    fx.up(view, 50, 50);
    assert.deepEqual(fx.selected(), initial, type + ' retires the pending click');
  }
  fx.down(fx.board, 50, 50);
  fx.down(fx.board, 50, 50, { pointerId: 2 });
  fx.up(view, 50, 50, 2);
  assert.deepEqual(fx.selected(), initial);
  fx.move(view, 80, 50, 2);
  fire(view, 'pointercancel', { pointerId: 2 });
  fx.loseCaptureAtViewport(2);
  fx.up(view, 50, 50);
  assert.deepEqual(fx.selected(), [], 'the original pointer can still click');
}, { mode: 'drag' }));

test('Hand, Space and modified releases preserve a blank Drag selection', () => withFixture(fx => {
  const initial = ['ptr/n2', 'ptr/n3'], view = fx.viewport;
  fx.frames.select(initial);
  view.dataset.tool = 'hand';
  fx.down(view, 50, 50);
  fx.up(view, 50, 50);
  assert.deepEqual(fx.selected(), initial);
  view.dataset.tool = 'select';
  fx.board.classList.add('fx-space');
  fx.down(fx.board, 50, 50);
  fx.board.classList.remove('fx-space');
  fx.up(view, 50, 50);
  assert.deepEqual(fx.selected(), initial);
  for (const key of ['ctrlKey', 'metaKey', 'shiftKey']) {
    fx.down(fx.board, 50, 50);
    fire(view, 'pointerup', { clientX: 50, clientY: 50, buttons: 0, [key]: true });
    assert.deepEqual(fx.selected(), initial, key);
  }
}, { mode: 'drag' }));

for (const mode of ['drag', 'standard']) {
  test('modified empty clicks preserve selection until a real marquee in ' + mode + ' mode', () => withFixture(fx => {
    const initial = ['ptr/n2', 'ptr/n3'];
    fx.frames.select(initial);
    const release = (x, y, mods) => {
      fire(fx.viewport, 'pointerup', { clientX: x, clientY: y, buttons: 0, ...mods });
      fx.dom.pumpFrames();
    };
    for (const mods of [{ ctrlKey: true }, { metaKey: true }]) {
      fx.down(fx.board, 50, 50, mods);
      assert.deepEqual(fx.selected(), initial, 'press does not flash an empty selection');
      release(52, 51, mods);
      assert.deepEqual(fx.selected(), initial, 'click within the drift threshold');
      assertClean(fx, 'modified click');
    }
    const ctrl = { ctrlKey: true };
    fx.down(fx.board, 50, 50, ctrl);
    fire(fx.viewport, 'pointermove', { clientX: 360, clientY: 280, ...ctrl });
    fx.dom.pumpFrames();
    assert.deepEqual(fx.selected(), ['ptr/n1']);
    fire(fx.viewport, 'pointercancel');
    assert.deepEqual(fx.selected(), initial);
    assertClean(fx, 'cancelled replacement');
    fx.down(fx.board, 50, 50, ctrl);
    release(360, 280, ctrl);
    assert.deepEqual(fx.selected(), ['ptr/n1'], 'a completed rectangle replaces the selection');
    fx.down(fx.board, 50, 50, ctrl);
    release(50, 50, {});
    assert.deepEqual(fx.selected(), [], 'releasing Ctrl before pointerup makes this a plain click');
    assertClean(fx, 'empty click');
  }, { mode }));
}

test('losing capture cancels the selected card gesture', captureLossNodeChecks);
test('pointercancel restores the drag, marquee and sizing state', pointercancelNodeChecks);
test('window blur restores the prior selection and layout', blurNodeChecks);
test('pointer drift below the threshold never records a move', driftThresholdNodeChecks);
test('foreign pointer events leave the current gesture intact', foreignPointerNodeChecks);

test('a secondary up alone cannot drop an Alt duplicate', () => withFixture(fx => {
  const id = 'ptr/n2';
  fx.press(id, { altKey: true });
  fx.moveBy(id, 30, 20);
  fire(fx.title(id), 'pointerup', { clientX: 800, clientY: 400, button: 2, buttons: 0 });
  assertClean(fx, 'secondary release without a primary up');
}));

test('a missing primary release on blank space cannot block the next drag', () => withFixture(fx => {
  fx.frames.select(['ptr/n1']);
  fx.down(fx.board, 50, 50);
  fire(fx.viewport, 'pointermove', { clientX: 50, clientY: 50, button: -1, buttons: 0 });
  assert.deepEqual(fx.selected(), ['ptr/n1']);
  fx.press('ptr/n2');
  assert.equal(fx.frames.busy(), true);
  fx.upBy('ptr/n2', 0, 0);
  assert.deepEqual(fx.selected(), ['ptr/n2']);
}, { mode: 'drag' }));

test('selection resize translates the collapsed middle card without stretching it', () => withFixture(fx => {
  const ids = ['ptr/n1', 'ptr/n2', 'ptr/n3'];
  const middle = fx.el(ids[1]);
  middle.dataset.collapsed = 'true';
  middle.style.height = '58px';
  middle.style.setProperty('--fx-base-height', '58px');
  fx.frames.refresh();
  fx.frames.select(ids);
  const boxes = () => ids.map(id => {
    const el = fx.el(id);
    return [el.offsetLeft, el.offsetTop, el.offsetWidth, el.offsetHeight];
  });
  const before = boxes();
  fx.down(fx.handle('E'), 962, 160);
  fx.move(fx.viewport, 1062, 160);
  fx.up(fx.viewport, 1062, 160);
  assert.deepEqual(boxes(), [[100, 100, 262, 120], [470, 100, 212, 58], [790, 100, 262, 120]]);
  assert.equal(fx.history.length, 1);
  assert.equal(fx.frames.sizeOf(ids[1]), undefined);
  const [layout, rows] = fx.history[0];
  layout.restore(rows);
  fx.frames.refresh(rows);
  assert.deepEqual(boxes(), before);
  assert.equal(fx.actions.length, 0);
}));

test('releasing only the secondary button leaves the primary drag active', () => withFixture(fx => {
  const id = 'ptr/n2', down = fx.press(id);
  const at = { clientX: down.clientX + 40, clientY: down.clientY + 12, button: 2 };
  // Chord changes are pointermove until the last button goes up.
  fire(fx.title(id), 'pointermove', { ...at, buttons: 3 });
  fire(fx.title(id), 'pointermove', { ...at, buttons: 1 });
  fx.dom.pumpFrames();
  assert.equal(fx.frames.busy(), true);
  assert.equal(fx.history.length, 0);
  fx.upBy(id, 70, 24);
  assertCommitOnce(fx, id, { x: 490, y: 124 }, 'secondary up before primary');
}));

test('a Drag-mode card click uses the release modifiers, unlike a standard move', () => {
  for (const key of ['ctrlKey','metaKey']) withFixture(fx => {
    const id='ptr/n2';
    for (const previous of [['ptr/n1'],['ptr/n1',id]]) {
      fx.frames.select(previous);
      fx.press(id,{[key]:true});
      fx.upBy(id,0,0);
      assert.deepEqual(fx.selected(),[id],key+' released before the primary button');
      assertClean(fx,'plain click after releasing '+key);
    }
  }, {mode:'drag'});
});
