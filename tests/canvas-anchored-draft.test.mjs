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
  nearestWireSegment,
  resolveSegmentAnchor,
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

const segmentAnchor = {
  scope: 'edge-1', id: 'n1', kind: 'segment',
  wire: { from: 'n1', to: 'n2', port: 0 }, x: 120, y: 40,
};

test('segment anchor resolves to the wire source node, including feed wires', () => {
  assert.deepEqual(
    resolveSegmentAnchor({ scope: 'edge-1', from: 'n1', to: 'n2', port: 0 }, { x: 200, y: 50 }),
    { scope: 'edge-1', id: 'n1', kind: 'segment', wire: { from: 'n1', to: 'n2', port: 0 }, x: 200, y: 50 });
  // A drawn `src` wire in a send rack originates at the feed node.
  assert.deepEqual(
    resolveSegmentAnchor({ scope: 'send-1', from: 'src', to: 'n2', port: 0, feed: 'edge-1/n1' }, { x: 9, y: 8 }),
    { scope: 'edge-1', id: 'n1', kind: 'segment', wire: { from: 'n1', to: 'n2', port: 0 }, x: 9, y: 8 });
  // A plain `src` wire anchors on the channel source itself.
  assert.equal(resolveSegmentAnchor({ scope: 'edge-1', from: 'src', to: 'n1', port: 0 }, { x: 1, y: 2 }).id, 'src');
  // Port anchoring is unaffected: a kindless anchor defaults to 'port'.
  const store = createAnchoredDraftStore();
  store.arm();
  assert.equal(store.begin(anchor, { x: 1, y: 2 }, 'port-1').anchorKind, 'port');
  assert.equal(store.get('port-1').wire, null);
});

test('segment anchor with an unknown or missing wire is rejected', () => {
  const point = { x: 1, y: 2 };
  assert.equal(resolveSegmentAnchor(null, point), null);
  assert.equal(resolveSegmentAnchor({ scope: 'edge-1', from: 'n1', port: 0 }, point), null);
  assert.equal(resolveSegmentAnchor({ from: 'n1', to: 'n2', port: 0 }, point), null);
  assert.equal(resolveSegmentAnchor({ scope: 'edge-1', from: 'n1', to: 'n2', port: 2 }, point), null);
  assert.equal(resolveSegmentAnchor({ scope: 'edge-1', from: 'out', to: 'n2', port: 0 }, point), null);
  assert.equal(resolveSegmentAnchor({ scope: 'edge-1', from: 'rec', to: 'n2', port: 0 }, point), null);
  assert.equal(resolveSegmentAnchor({ scope: 'edge-1', from: 'n1', to: 'rec', port: 0 }, point), null);
  assert.equal(resolveSegmentAnchor({ scope: 'edge-1', from: 'n1', to: 'src', port: 0 }, point), null);
  assert.equal(resolveSegmentAnchor({ scope: 'edge-1', from: 'n1', to: 'n1', port: 0 }, point), null);
  assert.equal(resolveSegmentAnchor({ scope: 'edge-1', from: 'src', to: 'n2', port: 0, feed: 'malformed' }, point), null);
  assert.equal(resolveSegmentAnchor({ scope: 'edge-1', from: 'n1', to: 'n2', port: 0 }, { x: NaN, y: 1 }), null);

  const store = createAnchoredDraftStore();
  store.arm();
  assert.throws(() => store.begin({ scope: 'edge-1', id: 'n1', kind: 'segment', x: 1, y: 1 }, { x: 2, y: 2 }), /requires a wire/);
  assert.throws(() => store.begin({ ...segmentAnchor, id: 'n2' }, { x: 2, y: 2 }), /must match the anchor/);
  assert.throws(() => store.begin({ ...segmentAnchor, wire: { ...segmentAnchor.wire, port: 2 } }, { x: 2, y: 2 }), /port must be 0 or 1/);
  assert.throws(() => store.begin({ ...segmentAnchor, wire: { from: 'n1', to: 'rec', port: 0 } }, { x: 2, y: 2 }), /not branchable/);
  assert.throws(() => store.begin({ ...segmentAnchor, kind: 'knot' }, { x: 2, y: 2 }), /kind/);
  assert.equal(store.count(), 0);
});

test('gate still refuses unknown, occupied, cycle and unauthorized destinations for segment anchors', () => {
  const frozen = deepFreeze(snapshot());
  const before = structuredClone(frozen);
  const store = createAnchoredDraftStore();
  store.arm();
  const draft = store.begin(segmentAnchor, { x: 200, y: 90 }, 'seg-1');
  assert.equal(draft.anchorKind, 'segment');
  assert.deepEqual(draft.wire, { from: 'n1', to: 'n2', port: 0 });
  assert.equal(draft.from, 'n1');
  assert.equal(isAnchoredDangling(draft), true);
  store.endDrag('seg-1');
  assert.deepEqual(store.checkCommit('seg-1', { to: 'nope', port: 0 }, frozen), { ok: false, reason: 'unknown-port' });
  assert.deepEqual(store.checkCommit('seg-1', { to: 'n2', port: 0 }, frozen), { ok: false, reason: 'occupied' });
  assert.deepEqual(store.checkCommit('seg-1', { to: 'n2', port: 1 }, frozen), { ok: false, reason: 'incompatible-port' });
  assert.deepEqual(store.checkCommit('seg-1', { to: 'n3', port: 0 }, frozen, { authorized: false }),
    { ok: false, reason: 'unauthorized' });
  assert.deepEqual(store.checkCommit('seg-1', { to: 'n3', port: 0 }, undefined), { ok: false, reason: 'no-snapshot' });
  const cycleSnapshot = {
    nodes: frozen.nodes,
    links: [
      { from: 'src', to: 'n2', port: 0 },
      { from: 'n2', to: 'n1', port: 0 },
      { from: 'n3', to: 'n2', port: 0 },
    ],
  };
  assert.deepEqual(store.checkCommit('seg-1', { to: 'n3', port: 0 }, cycleSnapshot), { ok: false, reason: 'cycle' });
  // Self-anchor: dropping on the anchor's own input is a loop.
  assert.deepEqual(store.checkCommit('seg-1', { to: 'n1', port: 0 }, frozen), { ok: false, reason: 'occupied' });
  // Every refusal leaves the draft dangling and the frozen snapshot intact.
  assert.equal(isAnchoredDangling(store.get('seg-1')), true);
  assert.deepEqual(frozen, before);
  // A passing gate commits through the plan only; the snapshot never changes.
  const converted = store.commit('seg-1', { to: 'n3', port: 1 }, frozen);
  assert.equal(converted.ok, true);
  assert.equal(converted.from, 'n1');
  assert.equal(store.has('seg-1'), false);
  assert.deepEqual(frozen, before);
  assert.deepEqual(frozen.links, [
    { from: 'src', to: 'n1', port: 0 },
    { from: 'n1', to: 'n2', port: 0 },
    { from: 'n2', to: 'out', port: 0 },
  ]);
});

test('nearestWireSegment picks the closest sampled line within tolerance', () => {
  const lineAt = y => ({
    getTotalLength: () => 400,
    getPointAtLength: t => ({ x: t, y }),
    getScreenCTM: () => ({ matrixTransform: p => ({ ...p }) }),
  });
  const upper = { line: lineAt(10) }, lower = { line: lineAt(50) };
  assert.equal(nearestWireSegment([upper, lower], { x: 200, y: 12 }), upper);
  assert.equal(nearestWireSegment([upper, lower], { x: 200, y: 55 }), lower);
  assert.equal(nearestWireSegment([upper, lower], { x: 200, y: 30 }), null);
  assert.equal(nearestWireSegment([upper, lower], { x: 500, y: 12 }), null);
  // Paths without geometry, or with a null CTM (detached/hidden), are skipped.
  const bare = { line: {} };
  const noCtm = { line: { ...lineAt(10), getScreenCTM: () => null } };
  assert.equal(nearestWireSegment([bare, noCtm], { x: 10, y: 10 }), null);
  assert.equal(nearestWireSegment([bare, upper], { x: 10, y: 10 }), upper);
});

test('DOM layer: segment press anchors on the wire source and commits through the gated path', t => {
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
  const arc = dom.doc.createElementNS('http://www.w3.org/2000/svg', 'g');
  arc.className = 'wire fx-arc';
  arc.dataset.scope = 'edge-1';
  arc.dataset.from = 'n1';
  arc.dataset.to = 'n2';
  arc.dataset.port = '0';
  const line = dom.doc.createElementNS('http://www.w3.org/2000/svg', 'path');
  line.className = 'line';
  const hit = dom.doc.createElementNS('http://www.w3.org/2000/svg', 'path');
  hit.className = 'hit';
  arc.append(line, hit);
  board.append(arc);
  const card = make('div', 120, 90);
  card.className = 'fx-card';
  card.dataset.scope = 'edge-1';
  card.dataset.fxKey = 'edge-1/n3';
  const input = make('button', 12, 12);
  input.className = 'fx-port';
  input.dataset.port = 'in';
  card.append(input);
  board.append(card);
  // Unusable wire: source is a terminal, so it must never anchor.
  const badArc = dom.doc.createElementNS('http://www.w3.org/2000/svg', 'g');
  badArc.className = 'wire fx-arc';
  badArc.dataset.scope = 'edge-1';
  badArc.dataset.from = 'out';
  badArc.dataset.to = 'n2';
  badArc.dataset.port = '0';
  const badLine = dom.doc.createElementNS('http://www.w3.org/2000/svg', 'path');
  badLine.className = 'line';
  badArc.append(badLine);
  board.append(badArc);

  const store = createAnchoredDraftStore();
  const commits = [];
  const mounted = mountAnchoredDraftLayer(board, {
    store, zh: false, editable: () => true,
    anchor: (scope, id) => (scope === 'edge-1' && id === 'n1' ? { x: 120, y: 45 } : null),
    getSnapshot: () => snapshot(),
    onCommit: plan => { commits.push(plan); },
  });
  t.after(() => mounted.dispose());
  assert.equal(mounted.arm(), true);
  // Terminal wire: no anchor.
  fire(badLine, 'pointerdown', { clientX: 120, clientY: 45, pointerId: 3 });
  assert.equal(store.count(), 0);
  // Direct press on the wire anchors on its source node.
  fire(line, 'pointerdown', { clientX: 200, clientY: 50, pointerId: 3 });
  assert.equal(store.count(), 1);
  const draft = store.get('anchored-1');
  assert.equal(draft.anchorKind, 'segment');
  assert.equal(draft.from, 'n1');
  assert.deepEqual(draft.wire, { from: 'n1', to: 'n2', port: 0 });
  assert.deepEqual([draft.anchorX, draft.anchorY], [120, 45]);
  assert.deepEqual([draft.x, draft.y], [200, 50]);
  assert.equal(board.querySelector('.fw-anchored-draft-anchor').dataset.anchorKind, 'segment');
  // Drag the free end onto the free n3 input and release: gated commit.
  fire(input, 'pointermove', { clientX: 420, clientY: 90, pointerId: 3 });
  fire(board, 'pointerup', { clientX: 420, clientY: 90, pointerId: 3 });
  assert.deepEqual(commits, [{ scope: 'edge-1', from: 'n1', to: 'n3', port: 0 }]);
  assert.equal(store.count(), 0);
  assert.equal(mounted.armed(), false);
});

test('DOM layer: sampled proximity anchors a wire the press missed directly', t => {
  const dom = createDom();
  t.after(dom.uninstall);
  const board = dom.doc.createElement('div');
  Object.assign(board.style, { left: '0px', top: '0px', width: '1000px', height: '640px' });
  board.className = 'board';
  dom.body.append(board);
  const arc = dom.doc.createElementNS('http://www.w3.org/2000/svg', 'g');
  arc.className = 'wire fx-arc';
  arc.dataset.scope = 'edge-1';
  arc.dataset.from = 'n2';
  arc.dataset.to = 'n3';
  arc.dataset.port = '0';
  const line = dom.doc.createElementNS('http://www.w3.org/2000/svg', 'path');
  line.className = 'line';
  line.getTotalLength = () => 400;
  line.getPointAtLength = t => ({ x: t, y: 50 });
  line.getScreenCTM = () => ({ matrixTransform: p => ({ ...p }) });
  arc.append(line);
  board.append(arc);
  const store = createAnchoredDraftStore();
  const mounted = mountAnchoredDraftLayer(board, {
    store, zh: false, editable: () => true,
    anchor: (scope, id) => (scope === 'edge-1' && id === 'n2' ? { x: 260, y: 45 } : null),
  });
  t.after(() => mounted.dispose());
  mounted.arm();
  // Press on the board itself, 5px off the sampled line (not on the arc).
  fire(board, 'pointerdown', { clientX: 200, clientY: 55, pointerId: 5 });
  assert.equal(store.count(), 1);
  assert.equal(store.get('anchored-1').anchorKind, 'segment');
  assert.equal(store.get('anchored-1').from, 'n2');
  // Far from every wire: no anchor.
  fire(board, 'pointerup', { clientX: 200, clientY: 55, pointerId: 5 });
  assert.equal(store.get('anchored-1').phase, 'dangling');
  fire(board, 'keydown', { key: 'Escape' });
  fire(board, 'pointerdown', { clientX: 200, clientY: 400, pointerId: 5 });
  assert.equal(store.count(), 0);
});

test('DOM layer: child-control blur keeps the draft; only window blur cancels it', t => {
  const dom = createDom();
  t.after(dom.uninstall);
  const board = dom.doc.createElement('div');
  Object.assign(board.style, { left: '0px', top: '0px', width: '1000px', height: '640px' });
  board.className = 'board';
  dom.body.append(board);
  const card = dom.doc.createElement('div');
  card.className = 'fx-card';
  card.dataset.scope = 'edge-1';
  card.dataset.fxKey = 'edge-1/n1';
  const port = dom.doc.createElement('button');
  port.className = 'fx-port';
  port.dataset.port = 'out';
  card.append(port);
  board.append(card);
  const blur = [];
  dom.win.addEventListener = (type, fn, options = {}) => {
    if (type !== 'blur') return;
    const entry = { fn, capture: !!options.capture };
    blur.push(entry);
    options.signal?.addEventListener('abort', () => {
      const index = blur.indexOf(entry);
      if (index >= 0) blur.splice(index, 1);
    }, { once: true });
  };
  const store = createAnchoredDraftStore();
  const mounted = mountAnchoredDraftLayer(board, {
    store, zh: false, editable: () => true,
    anchor: (scope, id) => (scope === 'edge-1' && id === 'n1' ? { x: 120, y: 45 } : null),
  });
  t.after(() => mounted.dispose());
  assert.equal(mounted.arm(), true);
  assert.equal(blur.length, 1);
  assert.equal(blur[0].capture, true);
  fire(port, 'pointerdown', { clientX: 120, clientY: 45, pointerId: 3 });
  fire(board, 'pointermove', { clientX: 300, clientY: 200, pointerId: 3 });
  fire(board, 'pointerup', { clientX: 300, clientY: 200, pointerId: 3 });
  assert.equal(store.count(), 1);
  assert.equal(store.get('anchored-1').phase, 'dangling');
  // A toolbar button taking focus dispatches blur at the old control and
  // window capture sees it with target=element: the draft must survive.
  blur[0].fn({ target: card });
  assert.equal(store.count(), 1);
  assert.equal(store.get('anchored-1').phase, 'dangling');
  assert.equal(mounted.armed(), true);
  assert.ok(board.querySelector('.fw-anchored-draft-preview'));
  // Losing the window itself (target=window) cancels and disarms.
  blur[0].fn({ target: dom.win });
  assert.equal(store.count(), 0);
  assert.equal(mounted.armed(), false);
  assert.equal(board.querySelector('.fw-anchored-draft-preview'), null);
});
