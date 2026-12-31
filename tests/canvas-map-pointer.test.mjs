// SPDX-License-Identifier: AGPL-3.0-only
// Minimap pointer checks: press/drag anchoring inside the viewport box, outside
// positioning, focus-loss cancellation, DPR independence and hidden-state recovery.
// ComfyUI_frontend f139c90, useMinimapInteraction.ts and useMinimapViewport.ts.
// Pointerdown calls the move handler immediately, including inside the viewport
// box. Exercise the real Studio camera with synthetic CSS layout and scroll
// delivery. The browser suite checks native layout and pointer capture.
import { canvasCamera } from '../apps/studio/canvas-camera.mjs';
import assert from 'node:assert/strict';
import test from 'node:test';
import { canvasMap } from '../apps/studio/canvas-map.mjs';
import { createDom, fire } from './canvas-dom-shim.mjs';

const clamp = (value, min, max) => Math.max(min, Math.min(max, value));
const pct = value => `${(value * 100).toFixed(3)}%`;
const near = (actual, expected, message) => assert.ok(
  Math.abs(actual - expected) <= 1e-6,
  `${message ?? 'value'}: expected ${expected}, got ${actual}`);

// Synthetic layout: a host with a scrolled viewport over a larger board, so the
// minimap is visible and every jump has a real scrollable range. The map panel
// sits at a fixed on-screen rect; the board map rect is what jump() divides by.
const HOST = { left: 0, top: 0, width: 1280, height: 800 };
const VIEW = { left: 40, top: 60, width: 960, height: 540 };
const BOARD = { left: 40, top: 60, width: 2400, height: 1500 };
const MAP = { left: 1000, top: 620, width: 196, height: 168 };
const MAP_BOARD = { left: 1006, top: 656, width: 184, height: 110 };
// Scroll(600,300) puts the viewport box at map fractions x 0.25..0.65,
// y 0.20..0.56 — (0.30,0.25) presses inside it, (0.75,0.70) outside.
const CENTRED = { x: 600, y: 300 };

function setup(overrides = {}) {
  const dom = createDom();
  const view = { ...VIEW, ...overrides.view };
  const boardBase = { ...BOARD, ...overrides.board };
  const maxScroll = {
    x: Math.max(0, boardBase.width - view.width),
    y: Math.max(0, boardBase.height - view.height)
  };

  // The shim's document/window listeners are no-ops; canvas-map subscribes to
  // window blur, document keydown and visibilitychange. Give both real
  // registries plus a direct dispatch helper for synthetic events.
  const registry = target => {
    const listeners = new Map();
    target.addEventListener = (type, fn) => {
      if (!listeners.has(type)) listeners.set(type, []);
      listeners.get(type).push(fn);
    };
    target.removeEventListener = (type, fn) => {
      const list = listeners.get(type);
      if (!list) return;
      const index = list.indexOf(fn);
      if (index >= 0) list.splice(index, 1);
    };
    return (type, init = {}) => {
      const event = {
        type, target: dom.body, bubbles: true, cancelable: true, defaultPrevented: false,
        altKey: false, shiftKey: false, ctrlKey: false, metaKey: false,
        repeat: false, isComposing: false, code: '', key: '',
        preventDefault() { this.defaultPrevented = true; },
        stopPropagation() {}, stopImmediatePropagation() {},
        ...init
      };
      for (const fn of [...(listeners.get(type) ?? [])]) fn.call(target, event);
      return event;
    };
  };
  const fireDoc = registry(dom.doc);
  const fireWin = registry(dom.win);
  if (overrides.dpr !== undefined) {
    dom.win.devicePixelRatio = overrides.dpr;

  }

  const host = dom.doc.createElement('div');
  host.className = 'graph-host';
  host._rect = { ...HOST };
  host.style.width = `${HOST.width}px`;
  host.style.height = `${HOST.height}px`;

  const viewport = dom.doc.createElement('div');
  viewport.className = 'graph-viewport';
  viewport._rect = { ...view };
  viewport.style.width = `${view.width}px`;
  viewport.style.height = `${view.height}px`;

  const board = dom.doc.createElement('div');
  board.className = 'graph-board';
  const state = {};
  const syncBoardRect = () => {
    const { tx = 0, ty = 0, scale = 1 } = state.camera ?? {};
    board._rect = {
      left: boardBase.left + tx - viewport.scrollLeft,
      top: boardBase.top + ty - viewport.scrollTop,
      width: boardBase.width * scale,
      height: boardBase.height * scale
    };
  };
  let pendingScroll = false;
  viewport.scrollTo = (x, y) => {
    if (viewport.scrollLeft !== x || viewport.scrollTop !== y) pendingScroll = true;
    viewport.scrollLeft = x;
    viewport.scrollTop = y;
  };
  const settle = () => {
    if (pendingScroll) fire(viewport, 'scroll');
    pendingScroll = false;
  };

  const addItem = (className, left, top, width, height) => {
    const el = dom.doc.createElement('span');
    el.className = className;
    el.style.left = `${left}px`;
    el.style.top = `${top}px`;
    el.style.width = `${width}px`;
    el.style.height = `${height}px`;
    board.appendChild(el);
    return el;
  };
  addItem('fx-card', 300, 200, 180, 120);
  addItem('fx-card', 900, 700, 220, 140);
  addItem('fx-frame', 500, 350, 600, 400);
  const wire = dom.doc.createElement('div');
  wire.className = 'wire';
  const line = dom.doc.createElementNS('http://www.w3.org/2000/svg', 'path');
  line.setAttribute('class', 'line');
  line.setAttribute('d', 'M 300 260 C 420 260 420 400 500 400');
  wire.appendChild(line);
  board.appendChild(wire);

  dom.body.appendChild(host);
  host.appendChild(viewport);
  const bounds = dom.doc.createElement('div');
  viewport.appendChild(bounds);
  bounds.appendChild(board);

  const zooms = [];
  const camera = canvasCamera({
    board, viewport, state, navigation: {}, changed(scale) {
      syncBoardRect();
      if (scale !== (zooms.at(-1) ?? 1)) zooms.push(scale);
    }
  });
  camera.present(boardBase.width, boardBase.height, 1, false);
  syncBoardRect();
  const api = canvasMap({
    board, viewport, zh: false, navigate: camera.navigateMap, prefs: {}
  });
  api.update();

  const rootEl = host.querySelector('.canvas-map');
  const mapEl = rootEl.querySelector('.canvas-map-board');
  const viewEl = rootEl.querySelector('.canvas-map-view');
  const toggleEl = rootEl.querySelector('.canvas-map-toggle');
  rootEl._rect = { ...MAP };
  mapEl._rect = { ...MAP_BOARD };

  const mapPoint = (fx, fy) => {
    const mr = mapEl.getBoundingClientRect();
    return { clientX: mr.left + fx * mr.width, clientY: mr.top + fy * mr.height };
  };
  const pointer = (type, fx, fy, init = {}) =>
    fire(mapEl, type, { ...mapPoint(fx, fy), pointerId: 7, button: 0, isPrimary: true, ...init });
  const press = (fx, fy, init) => pointer('pointerdown', fx, fy, init);
  const move = (fx, fy, init) => pointer('pointermove', fx, fy, init);
  const release = (fx, fy, init) => pointer('pointerup', fx, fy, init);

  const scroll = () => ({ x: viewport.scrollLeft - state.camera.tx, y: viewport.scrollTop - state.camera.ty });
  const setScroll = (x, y) => {
    viewport.scrollLeft = clamp(x, 0, maxScroll.x);
    viewport.scrollTop = clamp(y, 0, maxScroll.y);
    syncBoardRect();
  };
  const boxStyles = () => [viewEl.style.left, viewEl.style.top, viewEl.style.width, viewEl.style.height];
  // Independent recomputation of the visible rectangle the box must show; never
  // calls into the module under test.
  const expectedBox = () => {
    const br = board.getBoundingClientRect();
    const vr = viewport.getBoundingClientRect();
    const vw = viewport.clientWidth;
    const vh = viewport.clientHeight;
    const x1 = Math.max(br.left, vr.left), y1 = Math.max(br.top, vr.top);
    const x2 = Math.min(br.right, vr.left + vw), y2 = Math.min(br.bottom, vr.top + vh);
    return {
      x: (x1 - br.left) / br.width, y: (y1 - br.top) / br.height,
      w: (x2 - x1) / br.width, h: (y2 - y1) / br.height
    };
  };
  const settledBox = () => {
    const vis = expectedBox();
    return [pct(vis.x), pct(vis.y), pct(vis.w), pct(vis.h)];
  };
  // Where a press at board coordinates (boardX, boardY) must end up: centred in
  // the viewport, clamped to the scrollable range — the upstream centreViewOn
  // contract and the Studio jump() formula alike.
  const centreTarget = (boardX, boardY) => ({
    x: clamp(boardBase.left + boardX - (view.left + view.width / 2), 0, maxScroll.x),
    y: clamp(boardBase.top + boardY - (view.top + view.height / 2), 0, maxScroll.y)
  });
  const boardAt = (fx, fy) => ({ x: fx * boardBase.width, y: fy * boardBase.height });

  const teardown = () => {
    api.dispose();
    camera.dispose();
    dom.uninstall();
  };
  return {
    dom, api, host, viewport, board, rootEl, mapEl, viewEl, toggleEl, zooms, addItem,
    fireDoc, fireWin, mapPoint, pointer, press, move, release, settle,
    scroll, setScroll, boxStyles, expectedBox, settledBox, centreTarget, boardAt, maxScroll, teardown
  };
}

// Brings the scene to a mid-board scroll so the viewport box is interior and
// every press below has room to move in both axes.
function centre(s) {
  s.setScroll(CENTRED.x, CENTRED.y);
  s.api.update();
}

test('sanity: an overflowing viewport activates the minimap and paints the box', () => {
  const s = setup();
  try {
    assert.ok(s.rootEl, 'map root must be mounted');
    assert.equal(s.rootEl.hidden, false);
    assert.equal(s.viewEl.hidden, false);
    assert.deepEqual(s.boxStyles(), s.settledBox());
  } finally { s.teardown(); }
});

test('press inside the viewport box centres there, drag follows the pointer, release ends it', () => {
  // Upstream parity: handlePointerDown calls handlePointerMove (centre on the
  // pressed point) and every drag move re-centres; no anchor is held.
  const s = setup();
  try {
    centre(s);
    const grabbed = s.boardAt(0.30, 0.25); // inside the 0.25..0.65 x 0.20..0.56 box
    const target = s.centreTarget(grabbed.x, grabbed.y);
    s.press(0.30, 0.25);
    assert.ok(s.rootEl.classList.contains('canvas-map-dragging'), 'dragging class on press');
    assert.ok(s.mapEl.hasPointerCapture(7), 'pointer capture on press');
    near(s.scroll().x, target.x, 'scroll.x after press');
    near(s.scroll().y, target.y, 'scroll.y after press');
    s.settle(); // the browser delivers the scroll event before the next step

    // The press snaps to the box centre — it is not held at its previous
    // relative position (upstream has no anchor-preserving branch either).
    const vis = s.expectedBox();
    const boxCentre = (vis.x + vis.w / 2) * BOARD.width;
    assert.ok(Math.abs(grabbed.x - boxCentre) < 1e-6,
      'pressed point sits at the box centre after the snap');
    assert.deepEqual(s.boxStyles(), s.settledBox(), 'box repaints once the scroll settles');

    // Drag: the viewport centre follows the pointer (upstream centre-follow).
    const moved = s.boardAt(0.55, 0.45);
    const movedTarget = s.centreTarget(moved.x, moved.y);
    s.move(0.55, 0.45);
    near(s.scroll().x, movedTarget.x, 'scroll.x after move');
    near(s.scroll().y, movedTarget.y, 'scroll.y after move');
    s.settle();
    assert.deepEqual(s.boxStyles(), s.settledBox(), 'box tracks the dragged scroll');

    // The originally grabbed point drifted out of the box: no relative anchor.
    const driftX = (grabbed.x - s.scroll().x) / VIEW.width;
    assert.ok(driftX < 0, `grabbed point must drift outside the box, got ${driftX}`);

    s.release(0.55, 0.45);
    assert.ok(!s.rootEl.classList.contains('canvas-map-dragging'), 'dragging class cleared on release');
    assert.ok(!s.mapEl.hasPointerCapture(7), 'capture released on release');
    const afterRelease = s.scroll();
    s.move(0.10, 0.10);
    assert.deepEqual(s.scroll(), afterRelease, 'moves after release are ignored');
  } finally { s.teardown(); }
});

test('press outside the viewport box positions the view; a bare click positions too; other buttons ignored', () => {
  const s = setup();
  try {
    centre(s);
    // Outside the box (0.75,0.70): pointerdown centres that board point.
    const outside = s.boardAt(0.75, 0.70);
    const target = s.centreTarget(outside.x, outside.y);
    s.press(0.75, 0.70);
    near(s.scroll().x, target.x, 'scroll.x after outside press');
    near(s.scroll().y, target.y, 'scroll.y after outside press');
    s.settle();
    s.release(0.75, 0.70);

    // A bare click (no pointer sequence) also positions — Studio's extra click
    // listener; upstream achieves the same through pointerdown.
    const clickPoint = s.boardAt(0.70, 0.30);
    const clickTarget = s.centreTarget(clickPoint.x, clickPoint.y);
    fire(s.mapEl, 'click', { ...s.mapPoint(0.70, 0.30), detail: 0 });
    near(s.scroll().x, clickTarget.x, 'scroll.x after bare click');
    near(s.scroll().y, clickTarget.y, 'scroll.y after bare click');
    s.settle();

    // Right button and non-primary pointers never start a drag (Studio gating).
    const before = s.scroll();
    fire(s.mapEl, 'pointerdown', { ...s.mapPoint(0.5, 0.5), pointerId: 8, button: 2, isPrimary: true });
    fire(s.mapEl, 'pointerdown', { ...s.mapPoint(0.5, 0.5), pointerId: 9, button: 0, isPrimary: false });
    assert.deepEqual(s.scroll(), before, 'non-primary presses must not move the view');
    assert.ok(!s.rootEl.classList.contains('canvas-map-dragging'), 'non-primary presses do not drag');

    // A primary press still works afterwards.
    s.press(0.5, 0.5);
    assert.ok(s.rootEl.classList.contains('canvas-map-dragging'), 'primary press still drags');
    s.release(0.5, 0.5);
  } finally { s.teardown(); }
});

test('an edge click and wheel can centre the point beyond the native scroll range', () => {
  const s = setup();
  try {
    centre(s);
    const check = (x, y, scale) => {
      const rect = s.board.getBoundingClientRect();
      near(rect.left + x * rect.width, VIEW.left + VIEW.width / 2, 'centre x');
      near(rect.top + y * rect.height, VIEW.top + VIEW.height / 2, 'centre y');
      near(rect.width / BOARD.width, scale, 'scale');
    };
    s.press(0.02, 0.03);
    check(0.02, 0.03, 1);
    s.release(0.02, 0.03);
    fire(s.mapEl, 'keydown', { key: 'ArrowRight' });
    check(0.12, 0.03, 1);
    fire(s.mapEl, 'keydown', { key: 'ArrowLeft', shiftKey: true });
    check(0, 0.03, 1);
    const wheel = (deltaY, deltaMode) => fire(s.mapEl, 'wheel', {
      ...s.mapPoint(0.98, 0.97), deltaY, deltaMode
    });
    wheel(-120, 0);
    check(0.98, 0.97, 1.1);
    wheel(1, 1);
    check(0.98, 0.97, 0.99);
    wheel(0, 2);
    check(0.98, 0.97, 0.99);
    for (let i = 0; i < 30; i++) wheel(-1, 1);
    const atLimit = s.zooms.at(-1);
    assert.ok(atLimit <= 10 && atLimit * 1.1 > 10);
    fire(s.mapEl, 'wheel', { ...s.mapPoint(0.1, 0.1), deltaY: -1 });
    check(0.98, 0.97, atLimit);
  } finally { s.teardown(); }
});

test('a second primary pointer and a trailing browser click cannot replay a drag', () => {
  const s = setup();
  try {
    s.press(0.4, 0.45);
    const before = s.scroll();
    s.press(0.7, 0.9, { pointerId: 8 });
    assert.ok(s.mapEl.hasPointerCapture(7));
    assert.ok(!s.mapEl.hasPointerCapture(8));
    s.fireWin('blur');
    fire(s.mapEl, 'click', { ...s.mapPoint(0.8, 0.2), detail: 1 });
    assert.deepEqual(s.scroll(), before);
  } finally { s.teardown(); }
});

test('window blur cancels the drag and a fresh press re-arms (focus-loss cancel)', () => {
  // Studio superset: upstream has no blur handler (it pauses on document
  // hidden); canvas-map must cancel cleanly so a lost focus never leaves a
  // captured drag behind.
  const s = setup();
  try {
    centre(s);
    const grabbed = s.boardAt(0.30, 0.25);
    const target = s.centreTarget(grabbed.x, grabbed.y);
    s.press(0.30, 0.25);
    near(s.scroll().x, target.x, 'scroll.x after press');
    s.fireWin('blur');
    assert.ok(!s.rootEl.classList.contains('canvas-map-dragging'), 'blur clears the dragging class');
    assert.ok(!s.mapEl.hasPointerCapture(7), 'blur releases pointer capture');
    const cancelled = s.scroll();
    s.move(0.90, 0.90);
    assert.deepEqual(s.scroll(), cancelled, 'moves after blur are ignored');
    s.release(0.90, 0.90);
    assert.deepEqual(s.scroll(), cancelled, 'release after blur changes nothing');
    s.fireWin('blur'); // no drag in flight: must be a no-op, not a throw

    // Re-arm: a new drag works after the cancelled one.
    const moved = s.boardAt(0.55, 0.45);
    const movedTarget = s.centreTarget(moved.x, moved.y);
    s.press(0.55, 0.45);
    near(s.scroll().x, movedTarget.x, 're-armed scroll.x');
    near(s.scroll().y, movedTarget.y, 're-armed scroll.y');
    s.release(0.55, 0.45);
  } finally { s.teardown(); }
});

test('pointercancel and lostpointercapture end the drag; foreign pointer ids are ignored', () => {
  const s = setup();
  try {
    centre(s);
    s.press(0.30, 0.25);
    fire(s.mapEl, 'pointercancel', { pointerId: 8 }); // foreign id: drag survives
    assert.ok(s.rootEl.classList.contains('canvas-map-dragging'), 'foreign pointercancel ignored');
    fire(s.mapEl, 'pointercancel', { pointerId: 7 });
    assert.ok(!s.rootEl.classList.contains('canvas-map-dragging'), 'pointercancel ends the drag');
    assert.ok(!s.mapEl.hasPointerCapture(7), 'pointercancel releases capture');
    const afterCancel = s.scroll();
    s.move(0.90, 0.90);
    assert.deepEqual(s.scroll(), afterCancel, 'moves after cancel are ignored');

    s.press(0.40, 0.30);
    fire(s.mapEl, 'lostpointercapture', { pointerId: 8 }); // foreign id: survives
    assert.ok(s.rootEl.classList.contains('canvas-map-dragging'), 'foreign lostpointercapture ignored');
    fire(s.mapEl, 'lostpointercapture', { pointerId: 7 });
    assert.ok(!s.rootEl.classList.contains('canvas-map-dragging'), 'lostpointercapture ends the drag');
  } finally { s.teardown(); }
});

test('a second non-primary pointer cannot hijack or end the drag', () => {
  const s = setup();
  try {
    centre(s);
    s.press(0.30, 0.25);
    fire(s.mapEl, 'pointerdown', { ...s.mapPoint(0.5, 0.5), pointerId: 8, button: 0, isPrimary: false });
    assert.ok(!s.mapEl.hasPointerCapture(8), 'second pointer is not captured');
    assert.ok(s.mapEl.hasPointerCapture(7), 'first pointer keeps capture');
    const held = s.scroll();
    fire(s.mapEl, 'pointermove', { ...s.mapPoint(0.9, 0.9), pointerId: 8 });
    assert.deepEqual(s.scroll(), held, 'moves from the foreign pointer are ignored');
    fire(s.mapEl, 'pointerup', { ...s.mapPoint(0.9, 0.9), pointerId: 8 });
    assert.ok(s.rootEl.classList.contains('canvas-map-dragging'), 'foreign pointerup does not end the drag');
    const moved = s.boardAt(0.55, 0.45);
    const target = s.centreTarget(moved.x, moved.y);
    s.move(0.55, 0.45);
    near(s.scroll().x, target.x, 'first pointer still drives the view');
    s.release(0.55, 0.45);
    assert.ok(!s.rootEl.classList.contains('canvas-map-dragging'), 'first pointerup ends the drag');
  } finally { s.teardown(); }
});

test('viewport scroll repaints the box only while subscribed; dispose unbinds and removes everything', () => {
  const s = setup();
  try {
    const initialBox = s.boxStyles();
    s.setScroll(300, 200);
    assert.deepEqual(s.boxStyles(), initialBox,
      'no repaint without a scroll event (no polling)');
    fire(s.viewport, 'scroll');
    assert.deepEqual(s.boxStyles(), s.settledBox(), 'scroll repaints the box');

    s.press(0.30, 0.25);
    assert.ok(s.rootEl.classList.contains('canvas-map-dragging'));
    const before = s.scroll();
    s.api.dispose();
    assert.ok(!s.rootEl.classList.contains('canvas-map-dragging'), 'dispose cancels the drag');
    assert.ok(!s.mapEl.hasPointerCapture(7), 'dispose releases capture');
    assert.equal(s.rootEl.parentNode, null, 'dispose removes the map node');
    assert.equal(s.host.querySelector('.canvas-map'), null);
    s.fireWin('blur');
    s.fireDoc('keydown', { altKey: true, shiftKey: true, code: 'KeyM' });
    fire(s.viewport, 'scroll');
    s.press(0.9, 0.9);
    assert.deepEqual(s.scroll(), before, 'disposed map ignores events');
    assert.deepEqual(s.zooms, [], 'disposed map never touches zoom');
  } finally { s.teardown(); }
});

test('identical gesture at DPR 1/1.25/1.5/2 gives identical results (camera stays DPR-independent)', () => {
  // Parity audit D2: nothing in the minimap camera path may read the backing
  // store device pixel ratio. The shim has no DPR coupling, so this pins the
  // invariant: any future DPR read changes one of the recorded outcomes.
  const runs = [];
  for (const dpr of [1, 1.25, 1.5, 2]) {
    const s = setup({ dpr });
    try {
      centre(s);
      s.press(0.30, 0.25);
      s.settle();
      const afterDown = { scroll: s.scroll(), styles: s.boxStyles() };
      s.move(0.55, 0.45);
      s.settle();
      const afterMove = { scroll: s.scroll(), styles: s.boxStyles() };
      s.release(0.55, 0.45);
      for (const value of [...afterDown.styles, ...afterMove.styles]) {
        assert.ok(Number.isFinite(parseFloat(value)), `DPR ${dpr}: non-finite style ${value}`);
      }
      runs.push({ dpr, afterDown, afterMove });
    } finally { s.teardown(); }
  }
  // The gesture must actually move, otherwise the equality below is vacuous.
  assert.notDeepStrictEqual(runs[0].afterDown.scroll, { x: CENTRED.x, y: CENTRED.y },
    'the recorded gesture must move the view');
  assert.notDeepStrictEqual(runs[0].afterMove.scroll, runs[0].afterDown.scroll,
    'the drag must keep moving the view');
  for (const run of runs.slice(1)) {
    assert.deepStrictEqual(run.afterDown, runs[0].afterDown, `DPR ${run.dpr} down result differs`);
    assert.deepStrictEqual(run.afterMove, runs[0].afterMove, `DPR ${run.dpr} move result differs`);
  }
});

test('fractional layout rects keep the press-centring invariant finite', () => {
  // Non-integer DPR layouts hand the canvas fractional rects; jump() must stay
  // exact enough to centre and never emit NaN styles.
  const s = setup({
    view: { left: 40.5, top: 60.25, width: 960.5, height: 540.5 },
    board: { left: 40.5, top: 60.25, width: 2400.5, height: 1500.5 }
  });
  try {
    s.setScroll(600.5, 300.25);
    s.api.update();
    const first = s.boardAt(0.30, 0.25);
    const firstTarget = s.centreTarget(first.x, first.y);
    s.press(0.30, 0.25);
    near(s.scroll().x, firstTarget.x, 'fractional scroll.x');
    near(s.scroll().y, firstTarget.y, 'fractional scroll.y');
    s.settle();
    const moved = s.boardAt(0.55, 0.45);
    const movedTarget = s.centreTarget(moved.x, moved.y);
    s.move(0.55, 0.45);
    near(s.scroll().x, movedTarget.x, 'fractional moved scroll.x');
    near(s.scroll().y, movedTarget.y, 'fractional moved scroll.y');
    s.settle();
    for (const value of s.boxStyles()) {
      assert.ok(Number.isFinite(parseFloat(value)), `non-finite style ${value}`);
    }
    assert.deepEqual(s.boxStyles(), s.settledBox(), 'fractional box stays consistent');
    s.release(0.55, 0.45);
  } finally { s.teardown(); }
});

test('hiding the document mid-drag cancels it; restore re-arms and catches up hidden mutations', () => {
  const s = setup();
  try {
    centre(s);
    s.press(0.30, 0.25);
    s.settle();
    assert.ok(s.rootEl.classList.contains('canvas-map-dragging'));
    s.dom.doc.hidden = true;
    s.fireDoc('visibilitychange');
    assert.ok(!s.rootEl.classList.contains('canvas-map-dragging'), 'hidden cancels the drag');
    assert.ok(!s.mapEl.hasPointerCapture(7), 'hidden releases capture');

    // The scroll subscription is gone: a direct scroll no longer repaints.
    s.setScroll(900, 400);
    const stale = s.boxStyles();
    fire(s.viewport, 'scroll');
    assert.deepEqual(s.boxStyles(), stale, 'unsubscribed scroll must not repaint');

    // A mutation that arrives while hidden is painted after restore.
    s.addItem('fx-card', 900, 500, 100, 80);
    s.dom.doc.hidden = false;
    s.fireDoc('visibilitychange');
    assert.equal(s.rootEl.hidden, false, 'restore shows the map');
    const items = s.rootEl.querySelector('.canvas-map-items');
    const caught = [...items.children].some(node =>
      node.style.left === pct(900 / BOARD.width) && node.style.top === pct(500 / BOARD.height));
    assert.ok(caught, 'the card added while hidden must be painted after restore');

    // Re-arm: dragging works again after restore.
    const moved = s.boardAt(0.55, 0.45);
    const target = s.centreTarget(moved.x, moved.y);
    s.press(0.55, 0.45);
    near(s.scroll().x, target.x, 'restored scroll.x');
    near(s.scroll().y, target.y, 'restored scroll.y');
    s.release(0.55, 0.45);
  } finally { s.teardown(); }
});

test('Alt+Shift+M hide mid-drag cancels and restores; collapse ignores pointer input', () => {
  const s = setup();
  try {
    centre(s);
    s.press(0.30, 0.25);
    s.settle();
    assert.ok(s.rootEl.classList.contains('canvas-map-dragging'));
    const hide = { altKey: true, shiftKey: true, code: 'KeyM', target: s.dom.body };
    s.fireDoc('keydown', hide);
    assert.equal(s.rootEl.hidden, true, 'user hide hides the map');
    assert.ok(!s.rootEl.classList.contains('canvas-map-dragging'), 'user hide cancels the drag');
    assert.ok(!s.mapEl.hasPointerCapture(7), 'user hide releases capture');
    s.fireDoc('keydown', hide);
    assert.equal(s.rootEl.hidden, false, 'user show restores the map');

    const moved = s.boardAt(0.55, 0.45);
    const target = s.centreTarget(moved.x, moved.y);
    s.press(0.55, 0.45);
    near(s.scroll().x, target.x, 'restored drag scroll.x');
    near(s.scroll().y, target.y, 'restored drag scroll.y');
    s.release(0.55, 0.45);

    // Collapse: the map keeps its node but ignores pointer input; expand re-arms.
    fire(s.toggleEl, 'click');
    assert.ok(s.rootEl.classList.contains('canvas-map-collapsed'), 'collapse marks the map');
    const held = s.scroll();
    s.press(0.50, 0.50);
    assert.deepEqual(s.scroll(), held, 'collapsed map ignores presses');
    assert.ok(!s.rootEl.classList.contains('canvas-map-dragging'), 'collapsed map never drags');
    fire(s.toggleEl, 'click');
    assert.ok(!s.rootEl.classList.contains('canvas-map-collapsed'), 'expand clears the mark');
    const expanded = s.boardAt(0.50, 0.50);
    const expandedTarget = s.centreTarget(expanded.x, expanded.y);
    s.press(0.50, 0.50);
    near(s.scroll().x, expandedTarget.x, 'expanded scroll.x');
    near(s.scroll().y, expandedTarget.y, 'expanded scroll.y');
    s.release(0.50, 0.50);
  } finally { s.teardown(); }
});
