// SPDX-License-Identifier: AGPL-3.0-only
// Pure Node tests for finding existing canvas nodes. No DOM, no devices,
// synthetic descriptors only.
import assert from 'node:assert/strict';
import test from 'node:test';
import * as findNodes from '../apps/studio/canvas-find-nodes.mjs';
import {
  MAX_FIND_NODES,
  commitFindResult,
  createFindIndex,
  createFindState,
  handleKey,
  searchCanvasNodes,
  searchFindIndex,
} from '../apps/studio/canvas-find-nodes.mjs';

function deepFreeze(value) {
  if (value && typeof value === 'object') {
    for (const item of Object.values(value)) deepFreeze(item);
    Object.freeze(value);
  }
  return value;
}

const snapshot = () => [
  { id: 'mic', kind: 'input', title: 'Mic', label: 'Lead vocal' },
  { id: 'gain', kind: 'gain', title: 'Mic Gain' },
  { id: 'dyn', kind: 'compressor', title: 'Dyn', aliases: ['De-esser', 'gate'] },
  { id: 'verb', kind: 'reverb', title: 'Plate', aliases: ['echo plate'], visible: true },
  { id: 'hidden', kind: 'input', title: 'Mic Hidden', visible: false },
  { id: 'locked', kind: 'input', title: 'Locked Mic', locked: true },
];

test('module exposes only the documented pure API', () => {
  assert.equal(MAX_FIND_NODES, 1024);
  assert.deepEqual(Object.keys(findNodes).sort(), [
    'MAX_FIND_NODES',
    'commitFindResult',
    'createFindIndex',
    'createFindState',
    'handleKey',
    'searchCanvasNodes',
    'searchFindIndex',
  ].sort());
});

test('search matches title, label, kind and aliases, case-insensitively', () => {
  assert.deepEqual(searchCanvasNodes(snapshot(), 'LEAD').results.map(r => r.id), ['mic']); // label
  assert.deepEqual(searchCanvasNodes(snapshot(), 'COMP').results.map(r => r.id), ['dyn']); // kind
  assert.deepEqual(searchCanvasNodes(snapshot(), 'de-ESS').results.map(r => r.id), ['dyn']); // alias
  assert.deepEqual(searchCanvasNodes(snapshot(), 'vocal').results.map(r => r.id), ['mic']); // title/label
  assert.deepEqual(searchCanvasNodes(snapshot(), 'plate').results.map(r => r.id), ['verb']); // title
});

test('search normalizes full-width input with NFKC and ignores the id field', () => {
  assert.deepEqual(searchCanvasNodes(snapshot(), '\uFF45\uFF43\uFF48\uFF4F').results.map(r => r.id), ['verb']);
  assert.deepEqual(searchCanvasNodes(snapshot(), 'locked').results.map(r => r.id), ['locked']); // title only
  assert.deepEqual(searchCanvasNodes(snapshot(), 'no-such-node').results, []);
  // `mic` as an id alone must not match a node whose searchable fields lack it.
  assert.deepEqual(searchCanvasNodes([{ id: 'mic', kind: 'input', title: 'Channel' }], 'mic').results, []);
});

test('multi-token queries require every token to match some field (AND)', () => {
  // mic in title + gain in kind matches; either token alone is not enough.
  assert.deepEqual(searchCanvasNodes(snapshot(), 'mic gain').results.map(r => r.id), ['gain']);
  assert.deepEqual(searchCanvasNodes(snapshot(), 'MIC GAIN').results.map(r => r.id), ['gain']);
  assert.deepEqual(searchCanvasNodes(snapshot(), 'mic missing').results, []);
  assert.deepEqual(searchCanvasNodes(snapshot(), 'plate reverb').results.map(r => r.id), ['verb']);
});

test('ranking: exact title, then prefix, then substring, then kind/alias-only; ties keep snapshot order', () => {
  const nodes = [
    { id: 'kind-only', kind: 'echo-fx', title: 'Reverb A' },
    { id: 'alias-only', kind: 'plate', title: 'Plate', aliases: ['echo plate'] },
    { id: 'substring', kind: 'bus', title: 'Main Echo Bus' },
    { id: 'prefix', kind: 'delay', title: 'Echo Chamber' },
    { id: 'exact', kind: 'delay', title: 'Echo' },
  ];
  const { status, results } = searchCanvasNodes(nodes, 'echo');
  assert.equal(status, 'ok');
  assert.deepEqual(results, [
    { id: 'exact', kind: 'delay', locked: false, rank: 0 },
    { id: 'prefix', kind: 'delay', locked: false, rank: 1 },
    { id: 'substring', kind: 'bus', locked: false, rank: 2 },
    { id: 'kind-only', kind: 'echo-fx', locked: false, rank: 3 },
    { id: 'alias-only', kind: 'plate', locked: false, rank: 3 },
  ]);
  // Stable ties: snapshot order wins over alphabetical order.
  const ties = searchCanvasNodes([
    { id: 'second', kind: 'delay', title: 'Echo Two' },
    { id: 'first', kind: 'delay', title: 'Echo One' },
  ], 'echo');
  assert.deepEqual(ties.results.map(r => r.id), ['second', 'first']);
  // A title holding every token in scattered order still outranks kind-only.
  const scattered = searchCanvasNodes([
    { id: 'kind-only', kind: 'mic-gain', title: 'Rack' },
    { id: 'title-tokens', kind: 'input', title: 'Gain Mic' },
  ], 'mic gain');
  assert.deepEqual(scattered.results.map(r => [r.id, r.rank]), [['title-tokens', 2], ['kind-only', 3]]);
});

test('hidden nodes are excluded entirely; a missing visible means visible', () => {
  const nodes = snapshot();
  assert.deepEqual(searchCanvasNodes(nodes, 'hidden').results, []);
  assert.ok(!searchCanvasNodes(nodes, 'mic').results.some(r => r.id === 'hidden'));
  assert.ok(searchCanvasNodes(nodes, 'mic').results.some(r => r.id === 'mic')); // no `visible` field
  assert.ok(searchCanvasNodes(nodes, 'plate').results.some(r => r.id === 'verb')); // visible: true
});

test('locked nodes are findable, flagged locked, and Enter only locates them', () => {
  const nodes = snapshot();
  const { results } = searchCanvasNodes(nodes, 'locked mic');
  assert.deepEqual(results, [{ id: 'locked', kind: 'input', locked: true, rank: 0 }]); // 'locked mic' is an exact title match
  assert.equal(searchCanvasNodes(nodes, 'mic').results.find(r => r.id === 'mic').locked, false);
  let state = handleKey(createFindState(), 'ArrowDown', results, nodes);
  state = handleKey(state, 'Enter', results, nodes);
  assert.deepEqual(state.action, { type: 'locate', id: 'locked', kind: 'input' });
  assert.equal(state.done, true);
});

test('search never mutates a deep-frozen snapshot or its descriptors', () => {
  const nodes = deepFreeze(snapshot());
  const before = JSON.stringify(nodes);
  const { results } = searchCanvasNodes(nodes, 'mic');
  assert.ok(results.length > 0);
  assert.equal(JSON.stringify(nodes), before);
  const index = createFindIndex(nodes);
  assert.deepEqual(searchFindIndex(index, 'mic').results, results);
});

test('empty and whitespace queries yield no results', () => {
  for (const query of ['', '   ', '\t\n', undefined, null, 42]) {
    const outcome = searchCanvasNodes(snapshot(), query);
    assert.equal(outcome.status, 'ok');
    assert.deepEqual(outcome.results, []);
  }
});

test('overflow above 1024 descriptors fails closed; exactly 1024 is searched', () => {
  const many = Array.from({ length: 1025 }, (_, i) => ({ id: `n${i}`, kind: 'input', title: `Node ${i}` }));
  const overflow = searchCanvasNodes(many, 'node');
  assert.equal(overflow.status, 'overflow');
  assert.deepEqual(overflow.results, []);
  assert.deepEqual(createFindIndex(many), { status: 'overflow', size: 1025, entries: [] });
  const atBound = searchCanvasNodes(many.slice(0, 1024), 'node');
  assert.equal(atBound.status, 'ok');
  assert.equal(atBound.results.length, 1024);
  // A search built on an overflow index stays empty.
  assert.deepEqual(searchFindIndex(createFindIndex(many), 'node'), { status: 'overflow', results: [] });
  // Non-array snapshots fail closed too.
  assert.deepEqual(searchCanvasNodes('nope', 'node'), { status: 'invalid', results: [] });
});

test('ArrowDown / ArrowUp cycle with wrap-around and no-op without results', () => {
  const results = [{ id: 'a', kind: 'input', locked: false, rank: 0 }, { id: 'b', kind: 'input', locked: false, rank: 0 }, { id: 'c', kind: 'input', locked: false, rank: 0 }];
  let state = createFindState();
  assert.deepEqual(state, { activeIndex: -1, action: null, done: false });
  state = handleKey(state, 'ArrowDown', results);
  assert.equal(state.activeIndex, 0);
  state = handleKey(state, 'ArrowDown', results);
  state = handleKey(state, 'ArrowDown', results);
  assert.equal(state.activeIndex, 2);
  state = handleKey(state, 'ArrowDown', results);
  assert.equal(state.activeIndex, 0); // wraps
  state = handleKey(state, 'ArrowUp', results);
  assert.equal(state.activeIndex, 2); // wraps back
  state = handleKey(state, 'ArrowUp', results);
  assert.equal(state.activeIndex, 1);
  // Up from no selection selects the last result.
  assert.equal(handleKey(createFindState(), 'ArrowUp', results).activeIndex, 2);
  // No results: both arrows are no-ops.
  assert.deepEqual(handleKey(createFindState(), 'ArrowDown', []), createFindState());
  assert.deepEqual(handleKey(createFindState(), 'ArrowUp', []), createFindState());
  // Unknown keys are no-ops.
  assert.deepEqual(handleKey(state, 'x', results), state);
});

test('handleKey is pure: the input state is never mutated', () => {
  const results = [{ id: 'a', kind: 'input', locked: false, rank: 0 }];
  const state = Object.freeze(createFindState());
  const next = handleKey(state, 'ArrowDown', results);
  assert.notEqual(next, state);
  assert.deepEqual(state, { activeIndex: -1, action: null, done: false });
  assert.equal(next.activeIndex, 0);
});

test('Enter with no active result is a no-op; Enter commits a locate action', () => {
  const nodes = snapshot();
  const { results } = searchCanvasNodes(nodes, 'mic gain');
  assert.deepEqual(handleKey(createFindState(), 'Enter', results, nodes), createFindState());
  let state = handleKey(createFindState(), 'ArrowDown', results, nodes);
  state = handleKey(state, 'Enter', results, nodes);
  assert.deepEqual(state.action, { type: 'locate', id: 'gain', kind: 'gain' });
  assert.equal(state.done, true);
  // A finished session ignores further keys.
  assert.deepEqual(handleKey(state, 'ArrowDown', results, nodes), state);
});

test('Escape cancels the session', () => {
  const results = [{ id: 'a', kind: 'input', locked: false, rank: 0 }];
  const state = handleKey(handleKey(createFindState(), 'ArrowDown', results), 'Escape', results);
  assert.deepEqual(state.action, { type: 'cancel' });
  assert.equal(state.done, true);
});

test('committing re-resolves by id: removed, re-kinded, or newly hidden targets are stale', () => {
  const nodes = snapshot();
  const { results } = searchCanvasNodes(nodes, 'mic gain');
  const target = results[0];
  const active = handleKey(createFindState(), 'ArrowDown', results, nodes);
  const commit = current => handleKey(active, 'Enter', results, current).action;
  assert.deepEqual(commit(nodes), { type: 'locate', id: 'gain', kind: 'gain' });
  assert.deepEqual(commit(nodes.filter(n => n.id !== 'gain')), { type: 'stale' });
  assert.deepEqual(commit(nodes.map(n => n.id === 'gain' ? { ...n, kind: 'other' } : n)), { type: 'stale' });
  assert.deepEqual(commit(nodes.map(n => n.id === 'gain' ? { ...n, visible: false } : n)), { type: 'stale' });
  assert.deepEqual(commitFindResult(target, nodes), { type: 'locate', id: 'gain', kind: 'gain' });
  assert.deepEqual(commitFindResult(target, []), { type: 'stale' });
  assert.deepEqual(commitFindResult({ id: 'gain', kind: 'other' }, nodes), { type: 'stale' });
  assert.deepEqual(commitFindResult(null, nodes), { type: 'stale' });
  // An over-bound current snapshot fails closed as well.
  const huge = Array.from({ length: 1025 }, (_, i) => ({ id: `n${i}`, kind: 'input', title: `Node ${i}` }));
  assert.deepEqual(commitFindResult(target, huge), { type: 'stale' });
});

test('the API never emits an add, insert, activate or edit action', () => {
  const nodes = snapshot();
  const { results } = searchCanvasNodes(nodes, 'mic');
  const actions = [];
  let state = handleKey(createFindState(), 'ArrowDown', results, nodes);
  actions.push(handleKey(state, 'Enter', results, nodes).action);
  actions.push(handleKey(createFindState(), 'Escape', results).action);
  actions.push(commitFindResult(results[0], nodes));
  actions.push(commitFindResult(results[0], []));
  for (const action of actions) {
    assert.ok(action && typeof action.type === 'string');
    assert.ok(['locate', 'stale', 'cancel'].includes(action.type), `unexpected action ${action.type}`);
  }
  // Search and index results carry no action at all.
  assert.ok(searchCanvasNodes(nodes, 'mic').results.every(r => !('action' in r)));
  assert.ok(createFindIndex(nodes).entries.every(e => !('action' in e)));
});
