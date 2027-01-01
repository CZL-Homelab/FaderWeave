// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { canvasFrames, canvasLayout, movableCardIds, MOVE_SNAP_STEP, selectionMoveDelta, selectionMovePlan } from '../apps/studio/canvas-frames.mjs';
import { canvasHistory } from '../apps/studio/canvas-history.mjs';
import { studioMix } from '../packages/routes/studio.mjs';
import { mixSnapshot } from '../packages/routes/workflow.mjs';
import { createDom, fire } from './canvas-dom-shim.mjs';

// Pure helpers: Studio's snap step is the existing 16 logical pixels used
// when Shift snaps a drag in canvas-frames move(); the keyboard move must
// use exactly that step, filter pinned cards and channel rows, and clamp
// to the board like a drag.
test('selection move step is the existing Shift-drag snap step', () => {
  assert.equal(MOVE_SNAP_STEP, 16);
  assert.deepEqual(selectionMoveDelta('ArrowRight'), { x: 16, y: 0 });
  assert.deepEqual(selectionMoveDelta('ArrowLeft'), { x: -16, y: 0 });
  assert.deepEqual(selectionMoveDelta('ArrowDown'), { x: 0, y: 16 });
  assert.deepEqual(selectionMoveDelta('ArrowUp'), { x: 0, y: -16 });
  assert.deepEqual(selectionMoveDelta('ArrowRight', 8), { x: 8, y: 0 });
  for (const key of ['ArrowRight'.toLowerCase(), 'a', 'Enter', '', null, undefined]) {
    assert.equal(selectionMoveDelta(key), null, String(key));
  }
});

test('movable card ids keep order, drop duplicates, channels and pinned cards', () => {
  const pinned = id => id === 'rack/b';
  assert.deepEqual(movableCardIds(['rack/a', 'rack/b', 'rack/a', 'rack/c'], pinned), ['rack/a', 'rack/c']);
  assert.deepEqual(movableCardIds(['@in1', 'rack/a'], pinned), ['rack/a']);
  assert.deepEqual(movableCardIds(['rack/b'], pinned), []);
  assert.deepEqual(movableCardIds([], pinned), []);
  assert.deepEqual(movableCardIds(null, pinned), []);
  assert.deepEqual(movableCardIds(['rack/a', 1, null], () => false), ['rack/a']);
  assert.deepEqual(movableCardIds(['rack/a'], id => id === 'rack/a'), []);
});

test('selection move plan shifts by delta, preserves size and clamps to the board', () => {
  const bounds = { width: 1000, height: 640 };
  assert.deepEqual(
    selectionMovePlan([{ id: 'rack/a', x: 170, y: 180, width: 100, height: 60 }], { x: 16, y: 0 }, bounds),
    [['rack/a', { x: 186, y: 180, width: 100, height: 60 }]]);
  assert.deepEqual(
    selectionMovePlan([{ id: 'rack/a', x: 8, y: 8, width: 100, height: 60 }], { x: -16, y: -16 }, bounds),
    [['rack/a', { x: 0, y: 0, width: 100, height: 60 }]]);
  assert.deepEqual(
    selectionMovePlan([{ id: 'rack/a', x: 920, y: 600, width: 100, height: 60 }], { x: 16, y: 16 }, bounds),
    [['rack/a', { x: 900, y: 580, width: 100, height: 60 }]]);
  assert.deepEqual(selectionMovePlan([], { x: 16, y: 0 }, bounds), []);
});

// Mount the real canvasFrames with the DOM shim: synthetic stopped mix,
// no devices, no audio. Pinned state comes from dataset.pinned, as the
// renderer sets it from the pin flag.
function mount(t) {
  const dom = createDom(), create = dom.doc.createElement;
  dom.doc.createElement = tag => Object.assign(create(tag), {
    toggleAttribute(k, on) { if (on) this.setAttribute(k, ''); else this.removeAttribute(k); },
    after(el) { this.parentElement.append(el); }, select() {}
  });
  let frames;
  t.after(() => { try { frames?.dispose(); } finally { dom.uninstall(); } });
  function add(parent, cls, tag = 'div', x = 0, y = 0, w = 1000, h = 640) {
    const el = dom.doc.createElement(tag);
    el.className = cls;
    Object.assign(el.style, { left: x + 'px', top: y + 'px', width: w + 'px', height: h + 'px' });
    parent.append(el);
    return el;
  }
  const viewport = add(dom.body, 'viewport'), board = add(viewport, 'board');
  const layout = canvasLayout('move-selection-test');
  const pinned = new Set();
  const cards = ['a', 'b', 'c'].map((id, i) => {
    const el = add(board, 'fx-card', 'section', [170, 290, 470][i], 180, 100, 60);
    Object.assign(el.dataset, { fxKey: 'rack/' + id, kind: 'gain', collapsed: 'true' });
    el.style.setProperty('--fx-base-height', '60px');
    return el;
  });
  const mix = studioMix(2, 2, true), past = [], future = [], history = canvasHistory();
  const renderSelection = ids => {
    for (const el of cards) el.dataset.pinned = String(pinned.has(el.dataset.fxKey));
    frames.refresh();
    frames.select(ids);
    viewport.focus();
  };
  const travel = (from, to) => history.travelLayout(from, to, true, (_, rows) => renderSelection(rows.ids));
  frames = canvasFrames({ viewport, board, layout, zh: false, navigation: { guides: false },
    renderSelection, channelHandles: () => [], channelPositions: new Map(), reroutes: () => [],
    editable: () => true, change() {}, focus() {}, action() {}, menu() {},
    grow(w, h) { board.style.width = w + 'px'; board.style.height = h + 'px'; },
    recordLayout(owner, before, after) {
      const entry = mixSnapshot(mix);
      history.markLayout(entry, owner, before, after);
      past.push(entry);
      future.length = 0;
    }});
  renderSelection([]);
  const positions = ids => frames.positions(ids);
  const key = (keyName, mods = {}) => {
    const down = fire(viewport, 'keydown', { key: keyName, ...mods });
    const up = fire(viewport, 'keyup', { key: keyName, ...mods });
    return { down, up };
  };
  return { dom, viewport, board, layout, frames, cards, past, positions, key,
    select: ids => renderSelection(ids),
    pin(id, on = true) { on ? pinned.add('rack/' + id) : pinned.delete('rack/' + id); },
    reapplyPinned() { renderSelection(frames.selected()); },
    undo: () => travel(past, future), redo: () => travel(future, past) };
}

test('Shift+Arrow moves all selected cards by one step, commits on keyup and undoes as one entry', t => {
  const { frames, viewport, positions, key, select, undo, redo, past, dom } = mount(t);
  select(['rack/a', 'rack/b']);
  const start = positions(['rack/a', 'rack/b', 'rack/c']);
  assert.deepEqual(start, [{ x: 170, y: 180 }, { x: 290, y: 180 }, { x: 470, y: 180 }]);
  assert.equal(dom.doc.activeElement, viewport);

  // Keydown alone moves nothing; the move commits on key release.
  const down = fire(viewport, 'keydown', { key: 'ArrowRight', shiftKey: true });
  assert.equal(down.defaultPrevented, true);
  assert.deepEqual(positions(['rack/a', 'rack/b']), start.slice(0, 2));
  fire(viewport, 'keyup', { key: 'ArrowRight', shiftKey: true });
  assert.deepEqual(positions(['rack/a', 'rack/b', 'rack/c']),
    [{ x: 186, y: 180 }, { x: 306, y: 180 }, { x: 470, y: 180 }]);
  assert.deepEqual(frames.selected(), ['rack/a', 'rack/b']);
  assert.equal(dom.doc.activeElement, viewport);
  assert.equal(past.length, 1);

  key('ArrowUp', { shiftKey: true });
  assert.deepEqual(positions(['rack/a', 'rack/b']), [{ x: 186, y: 164 }, { x: 306, y: 164 }]);
  assert.equal(past.length, 2);

  // One undo reverses only the last move; a second restores the start exactly.
  assert.ok(undo());
  assert.deepEqual(positions(['rack/a', 'rack/b']), [{ x: 186, y: 180 }, { x: 306, y: 180 }]);
  assert.ok(undo());
  assert.deepEqual(positions(['rack/a', 'rack/b', 'rack/c']), start);
  assert.ok(redo());
  assert.deepEqual(positions(['rack/a', 'rack/b']), [{ x: 186, y: 180 }, { x: 306, y: 180 }]);
});

test('pinned cards do not move while an unpinned selection-mate does; all-pinned is a no-op', t => {
  const { frames, positions, key, select, pin, reapplyPinned, past } = mount(t);
  pin('b');
  select(['rack/a', 'rack/b']);
  const start = positions(['rack/a', 'rack/b']);
  key('ArrowRight', { shiftKey: true });
  assert.deepEqual(positions(['rack/a', 'rack/b']), [{ x: 186, y: 180 }, { x: 290, y: 180 }]);
  assert.deepEqual(frames.selected(), ['rack/a', 'rack/b']);
  assert.equal(past.length, 1);

  // Every selected card pinned: no movement and no history entry.
  pin('a');
  reapplyPinned();
  key('ArrowDown', { shiftKey: true });
  assert.deepEqual(positions(['rack/a', 'rack/b']), [{ x: 186, y: 180 }, { x: 290, y: 180 }]);
  assert.equal(past.length, 1);
});

test('no selection, plain arrows and modified arrows are no-ops', t => {
  const { frames, positions, key, select, past } = mount(t);
  const start = positions(['rack/a', 'rack/b']);
  key('ArrowRight', { shiftKey: true });
  assert.deepEqual(positions(['rack/a', 'rack/b']), start);
  select(['rack/a']);
  key('ArrowRight');
  assert.deepEqual(positions(['rack/a', 'rack/b']), start);
  key('ArrowRight', { shiftKey: true, ctrlKey: true });
  assert.deepEqual(positions(['rack/a', 'rack/b']), start);
  assert.equal(frames.selected().length, 1);
  assert.equal(past.length, 0);
});
