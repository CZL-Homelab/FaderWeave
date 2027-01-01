// SPDX-License-Identifier: AGPL-3.0-only
// Pure Node tests for reroute drafts. No devices, synthetic data only.
// Drafts are visual staging only: no audio, no route/mute/scene state.
// 转接点草稿纯 Node 测试：仅合成数据；草稿只做视觉暂存，不触碰音频/路由/场景。
import assert from 'node:assert/strict';
import test from 'node:test';
import {
  MAX_REROUTE_DRAFTS,
  REROUTE_DRAFT_HISTORY_LIMIT,
  createRerouteDraftStore,
  isDanglingDraft,
  mountRerouteDraftLayer,
  rerouteDraftStatus,
  validateDraftConversion,
} from '../apps/studio/canvas-reroute-draft.mjs';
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

function deepFreeze(value) {
  if (value && typeof value === 'object' && !Object.isFrozen(value)) {
    for (const child of Object.values(value)) deepFreeze(child);
    Object.freeze(value);
  }
  return value;
}

test('create, move and delete a draft, with generated and explicit ids', () => {
  const store = createRerouteDraftStore();
  const first = store.create(10, 20);
  assert.equal(first.id, 'draft-1');
  assert.deepEqual([first.x, first.y], [10, 20]);
  assert.equal(first.connected, false);
  assert.deepEqual(store.create(30, 40, 'mine'), { id: 'mine', x: 30, y: 40, connected: false, from: null, to: null, port: null });
  assert.equal(store.count(), 2);
  assert.equal(store.move('mine', 31, 41), true);
  assert.deepEqual([store.get('mine').x, store.get('mine').y], [31, 41]);
  assert.equal(store.move('missing', 0, 0), false);
  assert.equal(store.remove('missing'), false);
  assert.equal(store.remove('mine'), true);
  assert.equal(store.has('mine'), false);
  assert.equal(store.count(), 1);
  assert.throws(() => store.create(NaN, 0), TypeError);
  assert.throws(() => store.create(0, Infinity), TypeError);
});

test('duplicate ids are rejected and capped stores refuse further drafts', () => {
  const store = createRerouteDraftStore({ maxDrafts: 2 });
  store.create(0, 0, 'same');
  assert.throws(() => store.create(1, 1, 'same'), /Duplicate/);
  store.create(2, 2);
  assert.throws(() => store.create(3, 3), /Too many/);
  assert.equal(store.count(), 2);
  assert.equal(MAX_REROUTE_DRAFTS, 64);
});

test('undo and redo restore exact positions', () => {
  const store = createRerouteDraftStore();
  store.create(10, 20, 'a');
  store.move('a', 30, 40);
  store.move('a', 50, 60);
  assert.equal(store.undo(), true);
  assert.deepEqual([store.get('a').x, store.get('a').y], [30, 40]);
  assert.equal(store.undo(), true);
  assert.deepEqual([store.get('a').x, store.get('a').y], [10, 20]);
  assert.equal(store.redo(), true);
  assert.deepEqual([store.get('a').x, store.get('a').y], [30, 40]);
  // A fresh mutation clears the redo stack.
  store.move('a', 99, 99);
  assert.equal(store.canRedo(), false);
  assert.equal(store.redo(), false);
  assert.deepEqual([store.get('a').x, store.get('a').y], [99, 99]);
  assert.equal(createRerouteDraftStore().undo(), false);
  assert.equal(createRerouteDraftStore().redo(), false);
});

test('delete then undo restores the draft exactly, redo deletes again', () => {
  const store = createRerouteDraftStore();
  const draft = store.create(12, 34, 'gone');
  store.move('gone', 56, 78);
  assert.equal(store.remove('gone'), true);
  assert.equal(store.has('gone'), false);
  assert.equal(store.undo(), true);
  assert.deepEqual(store.get('gone'), { ...draft, x: 56, y: 78 });
  assert.equal(store.redo(), true);
  assert.equal(store.has('gone'), false);
});

test('history is bounded at 32 entries', () => {
  assert.equal(REROUTE_DRAFT_HISTORY_LIMIT, 32);
  const store = createRerouteDraftStore();
  for (let i = 1; i <= 40; i++) store.create(i * 10, i, 'd' + i);
  assert.equal(store.historyLength(), 32);
  for (let i = 0; i < 32; i++) assert.equal(store.undo(), true);
  assert.equal(store.undo(), false);
  // Only the first eight creates survive the evicted history.
  assert.deepEqual(store.list().map(d => d.id), ['d1', 'd2', 'd3', 'd4', 'd5', 'd6', 'd7', 'd8']);
});

test('drafts are dangling with EN/ZH status text until a gated conversion', () => {
  const store = createRerouteDraftStore();
  const draft = store.create(5, 6, 'a');
  assert.equal(isDanglingDraft(draft), true);
  assert.deepEqual(rerouteDraftStatus(draft), {
    dangling: true, label: 'Dangling reroute draft', hint: 'Connect a port to convert',
    text: 'Dangling reroute draft · Connect a port to convert',
  });
  assert.deepEqual(rerouteDraftStatus(draft, true), {
    dangling: true, label: '未连接的转接点草稿', hint: '连接端口以转换',
    text: '未连接的转接点草稿 · 连接端口以转换',
  });
  // A refused gate leaves the draft dangling and in the store.
  const refused = store.convert('a', { from: 'n1', to: 'n2', port: 0 }, snapshot());
  assert.equal(refused.ok, false);
  assert.equal(refused.reason, 'occupied');
  assert.equal(isDanglingDraft(store.get('a')), true);
  assert.equal(store.has('a'), true);
  // A passing pure gate does not mutate the draft; convert removes it.
  const gate = validateDraftConversion(draft, { from: 'n1', to: 'n3', port: 1 }, snapshot());
  assert.deepEqual(gate, { ok: true, from: 'n1', to: 'n3', port: 1 });
  assert.equal(isDanglingDraft(draft), true);
  const converted = store.convert('a', { from: 'n1', to: 'n3', port: 1 }, snapshot());
  assert.equal(converted.ok, true);
  assert.equal(store.has('a'), false);
  // Undo restores the draft as a dangling draft.
  assert.equal(store.undo(), true);
  assert.equal(isDanglingDraft(store.get('a')), true);
});

test('conversion gate refuses no endpoints, unknown ports, occupied and cycles', () => {
  const store = createRerouteDraftStore();
  const draft = store.create(0, 0, 'g');
  for (const bad of [undefined, null, {}, { from: 'n1' }, { to: 'n3' }, 'n1']) {
    assert.deepEqual(validateDraftConversion(draft, bad, snapshot()), { ok: false, reason: 'no-endpoints' });
  }
  assert.deepEqual(validateDraftConversion(draft, { from: 'n1', to: 'nope', port: 0 }, snapshot()),
    { ok: false, reason: 'unknown-port' });
  assert.deepEqual(validateDraftConversion(draft, { from: 'nope', to: 'n3', port: 0 }, snapshot()),
    { ok: false, reason: 'unknown-source' });
  // n1 already feeds n2: destination occupied.
  assert.deepEqual(validateDraftConversion(draft, { from: 'src', to: 'n1', port: 0 }, snapshot()),
    { ok: false, reason: 'occupied' });
  // A free Mix A destination that already reaches the source closes a loop:
  // src → n1 → n3(B) → n2, so n2 → n3(A) would feed n3 back into n2.
  const cycleSnapshot = {
    nodes: snapshot().nodes,
    links: [
      { from: 'src', to: 'n1', port: 0 },
      { from: 'n1', to: 'n3', port: 1 },
      { from: 'n3', to: 'n2', port: 0 },
      { from: 'n2', to: 'out', port: 0 },
    ],
  };
  assert.deepEqual(validateDraftConversion(draft, { from: 'n2', to: 'n3', port: 0 }, cycleSnapshot),
    { ok: false, reason: 'cycle' });
  assert.deepEqual(validateDraftConversion(draft, { from: 'n3', to: 'n3', port: 0 }, cycleSnapshot),
    { ok: false, reason: 'cycle' });
  // Port 1 exists only on a mix; port values outside A/B are invalid.
  assert.deepEqual(validateDraftConversion(draft, { from: 'n1', to: 'n2', port: 1 }, snapshot()),
    { ok: false, reason: 'incompatible-port' });
  assert.deepEqual(validateDraftConversion(draft, { from: 'n1', to: 'n3', port: 2 }, snapshot()),
    { ok: false, reason: 'invalid-port' });
  // Terminal and note rules mirror workflow validation.
  assert.deepEqual(validateDraftConversion(draft, { from: 'out', to: 'n3', port: 0 }, snapshot()),
    { ok: false, reason: 'invalid-endpoint' });
  assert.deepEqual(validateDraftConversion(draft, { from: 'n1', to: 'note1', port: 0 }, snapshot()),
    { ok: false, reason: 'invalid-endpoint' });
  assert.deepEqual(validateDraftConversion(draft, { from: 'n1', to: 'n3', port: 1 }, undefined),
    { ok: false, reason: 'no-snapshot' });
  assert.deepEqual(validateDraftConversion(undefined, { from: 'n1', to: 'n3', port: 1 }, snapshot()),
    { ok: false, reason: 'unknown-draft' });
  // Free destinations pass, including Mix B and the output.
  assert.deepEqual(validateDraftConversion(draft, { from: 'n1', to: 'n3', port: 0 }, snapshot()),
    { ok: true, from: 'n1', to: 'n3', port: 0 });
  assert.deepEqual(validateDraftConversion(draft, { from: 'n1', to: 'out', port: 0 }, {
    ...snapshot(), links: snapshot().links.filter(l => l.to !== 'out'),
  }), { ok: true, from: 'n1', to: 'out', port: 0 });
});

test('draft operations never mutate a deep-frozen graph snapshot', () => {
  const frozen = deepFreeze(snapshot());
  const before = structuredClone(frozen);
  const store = createRerouteDraftStore();
  store.create(1, 2, 'f');
  assert.equal(validateDraftConversion(store.get('f'), { from: 'n1', to: 'n3', port: 1 }, frozen).ok, true);
  const frozenCycle = deepFreeze({
    nodes: snapshot().nodes,
    links: [
      { from: 'src', to: 'n1', port: 0 },
      { from: 'n1', to: 'n3', port: 1 },
      { from: 'n3', to: 'n2', port: 0 },
      { from: 'n2', to: 'out', port: 0 },
    ],
  });
  assert.equal(validateDraftConversion(store.get('f'), { from: 'n2', to: 'n3', port: 0 }, frozenCycle).reason, 'cycle');
  assert.deepEqual(frozenCycle.links, [
    { from: 'src', to: 'n1', port: 0 },
    { from: 'n1', to: 'n3', port: 1 },
    { from: 'n3', to: 'n2', port: 0 },
    { from: 'n2', to: 'out', port: 0 },
  ]);
  assert.equal(store.convert('f', { from: 'n1', to: 'n3', port: 1 }, frozen).ok, true);
  store.undo();
  assert.deepEqual(frozen, before);
});

test('returned drafts and lists are copies, and clear resets session state', () => {
  const store = createRerouteDraftStore();
  const draft = store.create(1, 2, 'c');
  draft.x = 999;
  assert.equal(store.get('c').x, 1);
  store.list()[0].y = 999;
  assert.equal(store.get('c').y, 2);
  assert.equal(store.clear(), 1);
  assert.equal(store.count(), 0);
  assert.equal(store.canUndo(), false);
  assert.equal(store.canRedo(), false);
});

test('mount helper renders drafts, creates on empty board, drags and deletes', t => {
  const dom = createDom();
  t.after(dom.uninstall);
  const create = el => {
    const node = dom.doc.createElement(el);
    Object.assign(node.style, { left: '0px', top: '0px', width: '1000px', height: '640px' });
    return node;
  };
  const board = create('div');
  board.className = 'board';
  dom.body.append(board);
  const card = create('div');
  card.className = 'fx-card';
  board.append(card);
  const store = createRerouteDraftStore();
  const mounted = mountRerouteDraftLayer(board, { store, zh: false });
  t.after(() => mounted.dispose());
  assert.equal(board.querySelector('.fw-reroute-draft-layer'), mounted.layer);
  // No card or port under the pointer: pointerdown on the card creates nothing.
  fire(card, 'pointerdown', { clientX: 100, clientY: 100 });
  assert.equal(store.count(), 0);
  // Empty canvas creates a visibly dangling draft.
  fire(board, 'pointerdown', { clientX: 120, clientY: 80 });
  assert.equal(store.count(), 1);
  const knot = board.querySelector('.fw-reroute-draft');
  assert.ok(knot);
  assert.equal(knot.dataset.dangling, 'true');
  assert.equal(knot.textContent, 'Dangling');
  assert.equal(knot.getAttribute('aria-label'), 'Dangling reroute draft · Connect a port to convert');
  assert.deepEqual([store.get(knot.dataset.draftId).x, store.get(knot.dataset.draftId).y], [120, 80]);
  // Drag the knot to move only the draft.
  fire(knot, 'pointerdown', { clientX: 120, clientY: 80, pointerId: 7 });
  fire(board, 'pointermove', { clientX: 200, clientY: 160, pointerId: 7 });
  fire(board, 'pointerup', { clientX: 200, clientY: 160, pointerId: 7 });
  assert.deepEqual([store.get(knot.dataset.draftId).x, store.get(knot.dataset.draftId).y], [200, 160]);
  // Select + Delete removes it, and draft-only undo restores it.
  fire(board, 'keydown', { key: 'Delete' });
  assert.equal(store.count(), 0);
  fire(board, 'keydown', { key: 'z', ctrlKey: true });
  assert.equal(store.count(), 1);
  assert.deepEqual([store.list()[0].x, store.list()[0].y], [200, 160]);
});
