// SPDX-License-Identifier: AGPL-3.0-only
// Pure Node tests for anchored reroute drafts. No devices, synthetic data
// only. Anchored drafts are session-only visual state: they never mutate
// a graph snapshot, a route, a mute, a permission or a saved scene.
// 锚定草稿纯 Node 测试：仅合成数据；草稿从不改动图形快照、路由、静音或场景。
import assert from 'node:assert/strict';
import test from 'node:test';
import {
  anchoredDraftReasonText,
  anchoredDraftStatus,
  createAnchoredDraftStore,
  isAnchoredDangling,
  mountAnchoredDraftLayer,
} from '../apps/studio/canvas-anchored-draft.mjs';
import { createDom, fire } from './canvas-dom-shim.mjs';

const snapshot = () => ({
  nodes: [
    { id: 'src', kind: 'source' },
    { id: 'n1', kind: 'gain' },
    { id: 'n2', kind: 'gain' },
    { id: 'n3', kind: 'mix' },
    { id: 'note1', kind: 'note' },
    { id: 'out', kind: 'output' },
  ],
  links: [
    { from: 'src', to: 'n1', port: 0 },
    { from: 'n1', to: 'n2', port: 0 },
    { from: 'n2', to: 'out', port: 0 },
  ],
});

const anchor = { scope: 'edge-1', id: 'n1', x: 120, y: 40 };

function deepFreeze(value) {
  if (value && typeof value === 'object' && !Object.isFrozen(value)) {
    for (const child of Object.values(value)) deepFreeze(child);
    Object.freeze(value);
  }
  return value;
}

test('anchor is required: begin without armed mode or a valid output anchor fails', () => {
  const store = createAnchoredDraftStore();
  assert.throws(() => store.begin(anchor, { x: 200, y: 90 }), /armed/);
  store.arm();
  assert.throws(() => store.begin(null, { x: 200, y: 90 }), TypeError);
  assert.throws(() => store.begin({ scope: 'edge-1', x: 1, y: 1 }, { x: 2, y: 2 }), TypeError);
  assert.throws(() => store.begin({ scope: 'edge-1', id: 'out', x: 1, y: 1 }, { x: 2, y: 2 }), /terminal/);
  assert.throws(() => store.begin({ scope: 'edge-1', id: 'rec', x: 1, y: 1 }, { x: 2, y: 2 }), /terminal/);
  assert.throws(() => store.begin({ ...anchor, kind: 'note' }, { x: 2, y: 2 }), /note/);
  assert.throws(() => store.begin({ ...anchor, x: NaN }, { x: 2, y: 2 }), TypeError);
  assert.throws(() => store.begin(anchor, { x: 2, y: Infinity }), TypeError);
  assert.equal(store.count(), 0);
});

test('free end stays unconnected until a gated commit; status is EN/ZH anchored-not-connected', () => {
  const store = createAnchoredDraftStore();
  store.arm();
  const draft = store.begin(anchor, { x: 200, y: 90 }, 'a1');
  assert.equal(draft.scope, 'edge-1');
  assert.equal(draft.from, 'n1');
  assert.deepEqual([draft.anchorX, draft.anchorY], [120, 40]);
  assert.deepEqual([draft.x, draft.y], [200, 90]);
  assert.equal(draft.connected, false);
  assert.equal(draft.to, null);
  assert.equal(draft.port, null);
  assert.equal(isAnchoredDangling(draft), true);
  assert.deepEqual(anchoredDraftStatus(draft), {
    dangling: true, label: 'Anchored, not connected',
    hint: 'Drag to an input port to connect', text: 'Anchored, not connected · Drag to an input port to connect',
  });
  assert.deepEqual(anchoredDraftStatus(draft, true), {
    dangling: true, label: '已锚定，未连接', hint: '拖到输入端口以连接', text: '已锚定，未连接 · 拖到输入端口以连接',
  });
  // Moving the free end never connects it.
  assert.equal(store.moveFreeEnd('a1', 260, 120), true);
  assert.equal(store.endDrag('a1'), true);
  const dangling = store.get('a1');
  assert.equal(dangling.phase, 'dangling');
  assert.equal(dangling.connected, false);
  assert.equal(dangling.to, null);
  assert.equal(dangling.port, null);
  assert.equal(isAnchoredDangling(dangling), true);
});

test('only one active draft at a time; a second anchor does not disturb the first', () => {
  const store = createAnchoredDraftStore();
  store.arm();
  store.begin(anchor, { x: 10, y: 10 }, 'first');
  assert.throws(() => store.begin({ ...anchor, id: 'n2' }, { x: 20, y: 20 }), /already exists/);
  assert.equal(store.get('first').from, 'n1');
  assert.deepEqual([store.get('first').x, store.get('first').y], [10, 10]);
});

test('cancel, blur and scope-switch restore the original state exactly and disarm', () => {
  const snap = snapshot();
  const before = structuredClone(snap);
  const store = createAnchoredDraftStore();
  store.arm();
  store.begin(anchor, { x: 200, y: 90 }, 'c1');
  store.moveFreeEnd('c1', 240, 110);
  const cancelled = store.cancel('cancel');
  assert.deepEqual(cancelled, { cancelled: true, restored: true, reason: 'cancel' });
  assert.equal(store.count(), 0);
  assert.equal(store.isArmed(), false);
  assert.deepEqual(snap, before);

  store.arm();
  store.begin(anchor, { x: 200, y: 90 }, 'c2');
  assert.equal(store.blur().reason, 'blur');
  assert.equal(store.count(), 0);
  assert.equal(store.isArmed(), false);
  assert.deepEqual(snap, before);

  store.arm();
  store.begin(anchor, { x: 200, y: 90 }, 'c3');
  assert.equal(store.switchScope('other-edge'), true);
  assert.equal(store.count(), 0);
  assert.equal(store.isArmed(), false);
  assert.deepEqual(snap, before);

  // Same-scope switch keeps the draft but disarms.
  store.arm();
  store.begin(anchor, { x: 200, y: 90 }, 'c4');
  assert.equal(store.switchScope('edge-1'), false);
  assert.equal(store.count(), 1);
  assert.equal(store.isArmed(), false);
});

test('commit gate refuses unknown ports, occupied destinations, cycles and unauthorized edits', () => {
  const store = createAnchoredDraftStore();
  store.arm();
  store.begin(anchor, { x: 200, y: 90 }, 'g1');
  store.endDrag('g1');
  const snap = snapshot();
  // Unknown destination / source.
  assert.deepEqual(store.checkCommit('g1', { to: 'nope', port: 0 }, snap), { ok: false, reason: 'unknown-port' });
  assert.deepEqual(store.checkCommit('g1', { to: 'n3', port: 0 }, { ...snap, nodes: snap.nodes.filter(n => n.id !== 'n1') }),
    { ok: false, reason: 'unknown-source' });
  // n1 already feeds n2: occupied.
  assert.deepEqual(store.checkCommit('g1', { to: 'n2', port: 0 }, snap), { ok: false, reason: 'occupied' });
  // Port 1 exists only on a mix.
  assert.deepEqual(store.checkCommit('g1', { to: 'n2', port: 1 }, snap), { ok: false, reason: 'incompatible-port' });
  // A free Mix A destination that already reaches the anchor closes a loop:
  // n3 → n2 → n1, so anchoring n1 → n3 would feed n1 back into itself.
  const cycleSnapshot = {
    nodes: snap.nodes,
    links: [
      { from: 'src', to: 'n2', port: 0 },
      { from: 'n2', to: 'n1', port: 0 },
      { from: 'n3', to: 'n2', port: 0 },
    ],
  };
  assert.deepEqual(store.checkCommit('g1', { to: 'n3', port: 0 }, cycleSnapshot), { ok: false, reason: 'cycle' });
  // Authorization is the host's editable() gate.
  assert.deepEqual(store.checkCommit('g1', { to: 'n3', port: 0 }, snap, { authorized: false }),
    { ok: false, reason: 'unauthorized' });
  assert.deepEqual(store.checkCommit('g1', { to: 'n3', port: 0 }, undefined), { ok: false, reason: 'no-snapshot' });
  assert.deepEqual(store.checkCommit('missing', { to: 'n3', port: 0 }, snap), { ok: false, reason: 'unknown-draft' });
  // Every refusal leaves the draft dangling and in the store.
  assert.equal(store.has('g1'), true);
  assert.equal(isAnchoredDangling(store.get('g1')), true);
  // A passing gate is free and does not mutate the draft.
  assert.deepEqual(store.checkCommit('g1', { to: 'n3', port: 0 }, snap), { ok: true, from: 'n1', to: 'n3', port: 0 });
  assert.equal(isAnchoredDangling(store.get('g1')), true);
  // commit() removes only on success, undoably.
  const converted = store.commit('g1', { to: 'n3', port: 0 }, snap);
  assert.equal(converted.ok, true);
  assert.equal(converted.scope, 'edge-1');
  assert.equal(store.has('g1'), false);
  assert.equal(store.undo(), true);
  assert.equal(isAnchoredDangling(store.get('g1')), true);
  assert.equal(anchoredDraftReasonText('occupied'), 'Destination already connected');
  assert.equal(anchoredDraftReasonText('cycle', true), '会形成反馈环路');
});

test('draft operations never mutate a deep-frozen snapshot or its existing wires', () => {
  const frozen = deepFreeze(snapshot());
  const before = structuredClone(frozen);
  const store = createAnchoredDraftStore();
  store.arm();
  store.begin(anchor, { x: 200, y: 90 }, 'f1');
  store.moveFreeEnd('f1', 300, 150);
  store.endDrag('f1');
  assert.equal(store.checkCommit('f1', { to: 'n3', port: 1 }, frozen).ok, true);
  assert.equal(store.commit('f1', { to: 'n3', port: 1 }, frozen).ok, true);
  store.undo();
  assert.deepEqual(frozen, before);
  assert.deepEqual(frozen.links, [
    { from: 'src', to: 'n1', port: 0 },
    { from: 'n1', to: 'n2', port: 0 },
    { from: 'n2', to: 'out', port: 0 },
  ]);
});

test('draft-layer undo/redo restores only draft state; existing wires are untouched', () => {
  const store = createAnchoredDraftStore();
  store.arm();
  store.begin(anchor, { x: 10, y: 10 }, 'u1');
  store.moveFreeEnd('u1', 30, 40);
  store.endDrag('u1');
  assert.equal(store.undo(), true);
  assert.equal(store.get('u1').phase, 'dragging');
  assert.equal(store.undo(), true);
  assert.equal(store.count(), 0);
  assert.equal(store.redo(), true);
  assert.equal(store.get('u1').from, 'n1');
  assert.equal(store.discard('u1'), true);
  assert.equal(store.count(), 0);
  assert.equal(store.undo(), true);
  assert.equal(store.has('u1'), true);
  // Returned drafts are copies.
  const copy = store.get('u1');
  copy.x = 999;
  assert.notEqual(store.get('u1').x, 999);
});

test('DOM layer: arm, anchor on an output port, drag a free end, Escape cancels, dispose cleans up', t => {
  const dom = createDom();
  t.after(dom.uninstall);
  const make = (tag, width, height) => {
    const node = dom.doc.createElement(tag);
    Object.assign(node.style, { left: '0px', top: '0px', width: width + 'px', height: height + 'px' });
    return node;
  };
  const board = make('div', 1000, 640);
  board.className = 'board';
  dom.body.append(board);
  const card = make('div', 120, 90);
  card.className = 'fx-card';
  card.dataset.scope = 'edge-1';
  card.dataset.fxKey = 'edge-1/n1';
  const port = make('button', 12, 12);
  port.className = 'fx-port';
  port.dataset.port = 'out';
  card.append(port);
  board.append(card);

  const store = createAnchoredDraftStore();
  const mounted = mountAnchoredDraftLayer(board, {
    store, zh: false, editable: () => true,
    anchor: (scope, id) => (scope === 'edge-1' && id === 'n1' ? { x: 120, y: 45 } : null),
  });
  t.after(() => mounted.dispose());

  // Not armed: pressing the output port anchors nothing.
  fire(port, 'pointerdown', { clientX: 120, clientY: 45 });
  assert.equal(store.count(), 0);

  assert.equal(mounted.arm(), true);
  assert.equal(mounted.armed(), true);
  // A non-port pointerdown passes through without anchoring.
  fire(board, 'pointerdown', { clientX: 400, clientY: 300 });
  assert.equal(store.count(), 0);
  // Output-port pointerdown anchors; dragging moves only the free end.
  fire(port, 'pointerdown', { clientX: 120, clientY: 45, pointerId: 3 });
  assert.equal(store.count(), 1);
  assert.equal(store.get('anchored-1').from, 'n1');
  fire(board, 'pointermove', { clientX: 300, clientY: 200, pointerId: 3 });
  assert.deepEqual([store.get('anchored-1').x, store.get('anchored-1').y], [300, 200]);
  const preview = board.querySelector('.fw-anchored-draft-preview');
  assert.ok(preview);
  assert.match(preview.getAttribute('d'), /^M120,45 C/);
  assert.equal(preview.getAttribute('stroke-dasharray'), '6 4');
  assert.match(board.querySelector('.fw-anchored-draft-status').textContent, /Anchored, not connected/);
  fire(board, 'pointerup', { clientX: 300, clientY: 200, pointerId: 3 });
  assert.equal(store.get('anchored-1').phase, 'dangling');
  assert.equal(store.get('anchored-1').to, null);

  // Escape cancels the draft and disarms; the layer renders nothing.
  fire(board, 'keydown', { key: 'Escape' });
  assert.equal(store.count(), 0);
  assert.equal(mounted.armed(), false);
  assert.equal(board.querySelector('.fw-anchored-draft-layer').hidden, true);
});
