// SPDX-License-Identifier: AGPL-3.0-only
// Render-budget checks for the single-canvas wire layer.
// 单层画布布线渲染预算检查：纯合成场景，无设备、无音频、无浏览器。
//
// The dirty-region skip in canvas-board.place() may only ever remove work
// whose result is provably identical. These checks run the real board and
// wire modules on a minimal DOM shim and verify:
//   1. a no-change render performs no layout reads and no DOM writes;
//   2. every applied cable path still equals a brute-force recomputation
//      from the current card/sum/channel geometry and bends;
//   3. each geometry input (reset, visibility, channel boxes, bends, flags)
//      still forces a remeasurement;
//   4. ordering, hit paths, sums and the returned changes survive the skip;
//   5. a remount or reset recovers a full redraw.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { wireGeometryBudget } from '../apps/studio/canvas-render-budget.mjs';
import { wirePath } from '../apps/studio/canvas-knots.mjs';
import { createDom } from './canvas-dom-shim.mjs';
import { buildScene } from './canvas-budget-scene.mjs';

// --- pure module -----------------------------------------------------------

test('budget: first pass redraws, identical input does not', () => {
  const budget = wireGeometryBudget();
  const locations = { in1: { x: 10, y: 20, w: 30, h: 40 } };
  const bends = new Map([['a/b>c/d:0', [{ x: 100, y: 50 }]]]);
  const flags = new Map([['a/b', { lines: true }]]);
  const input = { locations, bends, flags };
  assert.equal(budget.redrawNeeded(input), true);
  assert.equal(budget.redrawNeeded(input), false);
  assert.equal(budget.redrawNeeded({ ...input }), false);
});

test('budget: every geometry input forces a redraw', () => {
  const locations = { in1: { x: 10, y: 20, w: 30, h: 40 } };
  const first = wireGeometryBudget();
  assert.equal(first.redrawNeeded({ locations }), true);
  assert.equal(first.redrawNeeded({ locations, reset: true }), true);
  assert.equal(first.redrawNeeded({ locations }), false);
  assert.equal(first.redrawNeeded({ locations, hiddenChanged: true }), true);
  assert.equal(first.redrawNeeded({ locations }), false);
  assert.equal(first.redrawNeeded({ locations, sumChanged: true }), true);
  assert.equal(first.redrawNeeded({ locations }), false);
  const moved = { in1: { x: 11, y: 20, w: 30, h: 40 } };
  assert.equal(first.redrawNeeded({ locations: moved }), true);
  assert.equal(first.redrawNeeded({ locations: moved }), false);
  const withBends = wireGeometryBudget();
  assert.equal(withBends.redrawNeeded({ bends: new Map() }), true);
  assert.equal(withBends.redrawNeeded({ bends: new Map([['k', [{ x: 1, y: 2 }]]]) }), true);
  assert.equal(withBends.redrawNeeded({ bends: new Map([['k', [{ x: 1, y: 2 }]]]) }), false);
  assert.equal(withBends.redrawNeeded({ bends: new Map([['k', [{ x: 1, y: 3 }]]]) }), true);
  const withFlags = wireGeometryBudget();
  assert.equal(withFlags.redrawNeeded({ flags: new Map([['k', { lines: true }]]) }), true);
  assert.equal(withFlags.redrawNeeded({ flags: new Map([['k', { lines: true }]]) }), false);
  assert.equal(withFlags.redrawNeeded({ flags: new Map([['k', { lines: false }]]) }), true);
});

test('budget: entry order and invalidation cannot hide a change', () => {
  const budget = wireGeometryBudget();
  const a = new Map([['x', [{ x: 1, y: 2 }]], ['y', [{ x: 3, y: 4 }]]]);
  const b = new Map([['y', [{ x: 3, y: 4 }]], ['x', [{ x: 1, y: 2 }]]]);
  assert.equal(budget.redrawNeeded({ bends: a }), true);
  assert.equal(budget.redrawNeeded({ bends: b }), false);
  budget.invalidate();
  assert.equal(budget.redrawNeeded({ bends: b }), true);
  const sums = wireGeometryBudget();
  assert.equal(sums.sumMoved('bus', 10, 20), true);
  assert.equal(sums.sumMoved('bus', 10, 20), false);
  assert.equal(sums.sumMoved('bus', 10, 21), true);
  sums.invalidate();
  assert.equal(sums.sumMoved('bus', 10, 21), true);
});

test('budget: unusable values fail open instead of caching a sentinel', () => {
  const budget = wireGeometryBudget();
  const badBox = { in1: { x: NaN, y: 0, w: 1, h: 1 } };
  const badBends = new Map([['k', 'not-a-list']]);
  const badPoints = new Map([['k', [{ x: 1, y: 2 }, { x: NaN, y: 3 }]]]);
  const badFlags = new Map([['k', 'not-an-object']]);
  assert.equal(budget.redrawNeeded({ locations: badBox }), true);
  assert.equal(budget.redrawNeeded({ locations: badBox }), true, 'consecutive invalid locations must still remeasure');
  assert.equal(budget.redrawNeeded({ bends: badBends }), true);
  assert.equal(budget.redrawNeeded({ bends: badBends }), true, 'consecutive invalid bend lists must still remeasure');
  assert.equal(budget.redrawNeeded({ bends: badPoints }), true);
  assert.equal(budget.redrawNeeded({ bends: badPoints }), true, 'consecutive non-finite bend points must still remeasure');
  assert.equal(budget.redrawNeeded({ flags: badFlags }), true);
  assert.equal(budget.redrawNeeded({ flags: badFlags }), true, 'consecutive invalid flags must still remeasure');
  // Recovery: the next valid geometry remeasures, then identical valid skips.
  const good = { in1: { x: 10, y: 20, w: 30, h: 40 } };
  assert.equal(budget.redrawNeeded({ locations: good }), true);
  assert.equal(budget.redrawNeeded({ locations: good }), false);
  // Invalid again after valid, then valid again: no cached sentinel may skip.
  assert.equal(budget.redrawNeeded({ locations: badBox }), true);
  assert.equal(budget.redrawNeeded({ locations: badBox }), true);
  assert.equal(budget.redrawNeeded({ locations: good }), true, 'recovery after invalid passes must remeasure');
  assert.equal(budget.redrawNeeded({ locations: good }), false);
});

test('budget: one unusable input fails the whole pass open', () => {
  const budget = wireGeometryBudget();
  const good = { in1: { x: 10, y: 20, w: 30, h: 40 } };
  const badBends = new Map([['k', 'not-a-list']]);
  assert.equal(budget.redrawNeeded({ locations: good }), true);
  assert.equal(budget.redrawNeeded({ locations: good }), false);
  assert.equal(budget.redrawNeeded({ locations: good, bends: badBends }), true);
  assert.equal(budget.redrawNeeded({ locations: good }), true,
    'the invalid pass left unknown applied state; valid geometry must remeasure');
  assert.equal(budget.redrawNeeded({ locations: good }), false);
});

test('budget: invalid bus-sum positions fail open too', () => {
  const sums = wireGeometryBudget();
  assert.equal(sums.sumMoved('bus', NaN, 20), true);
  assert.equal(sums.sumMoved('bus', NaN, 20), true, 'consecutive invalid sums must still report moved');
  assert.equal(sums.sumMoved('bus', 10, 20), true);
  assert.equal(sums.sumMoved('bus', 10, 20), false);
});

test('budget: a valid sum matching the pre-invalid position still remeasures', () => {
  const budget = wireGeometryBudget();
  const locations = { i: { x: 1, y: 0, w: 2, h: 2 } };
  const results = [10, 10, NaN, NaN, 10, 10].map(
    x => budget.redrawNeeded({ locations, sumChanged: budget.sumMoved('bus', x, 20) }));
  assert.deepEqual(results, [true, false, true, true, true, false],
    'the invalid passes applied unknown sums; returning to the old position must remeasure');
});

test('budget: adversarial key delimiters cannot collide signatures', () => {
  const budget = wireGeometryBudget();
  const box = { x: 1, y: 2, w: 3, h: 4 };
  assert.equal(budget.redrawNeeded({ locations: { 'a=b': box } }), true);
  assert.equal(budget.redrawNeeded({ locations: { 'a=b': box } }), false);
  assert.equal(budget.redrawNeeded({ locations: { a: box, b: box } }), true, 'a different key set remeasures');
  assert.equal(budget.redrawNeeded({ locations: { 'a=b': box } }), true, 'returning to the first key set remeasures');
  assert.equal(budget.redrawNeeded({ locations: { 'a=b': box } }), false);
});

test('budget module stays pure: no imports, no timers, no DOM', () => {
  const source = readFileSync(new URL('../apps/studio/canvas-render-budget.mjs', import.meta.url), 'utf8');
  assert.doesNotMatch(source, /^\s*import\s/m);
  assert.doesNotMatch(source, /setTimeout|setInterval|requestAnimationFrame|performance\.|Date\.now/);
  assert.doesNotMatch(source, /document|window|navigator/);
});

// --- integration on the real board -----------------------------------------

// Brute-force every applied cable path from the geometry the board currently
// exposes. This is the reference the dirty-region skip must never diverge
// from, no matter how many renders were skipped.
function bruteForcePaths(scene) {
  const { view, visual } = scene;
  const result = [];
  for (const group of view.layer.querySelectorAll('.wire')) {
    const { scope, from, to } = group.dataset;
    const port = Number(group.dataset.port);
    const knots = visual.bends.get(visual.wire(scope, { from, to, port })) || [];
    const a = view.anchor(scope, from, true, 0);
    const b = view.anchor(scope, to, false, port);
    result.push({ group, d: wirePath(a, b, knots) });
  }
  return result;
}
const appliedPaths = scene => scene.view.layer.querySelectorAll('.wire')
  .map(group => ({ group, d: group.querySelector('.line').getAttribute('d') }));
const snapshot = scene => appliedPaths(scene).map(({ group, d }) =>
  [group.dataset.scope, group.dataset.from, group.dataset.to, d,
    group.classList.contains('fx-lines-hidden'), group.style.display].join('|'));

function withScene(options, run) {
  const dom = createDom();
  try {
    const scene = buildScene(dom, options);
    run(scene, dom);
  } finally {
    dom.uninstall();
  }
}

test('no-change renders perform no layout reads and change nothing', () => withScene({ racks: 8 }, (scene, dom) => {
  scene.place();
  const before = snapshot(scene);
  assert.ok(before.length > 0);
  dom.resetCounts();
  for (let i = 0; i < 10; i++) scene.place();
  assert.equal(dom.count.offsetReads, 0, 'skipped renders must not read layout');
  assert.equal(dom.count.rectReads, 0);
  assert.equal(dom.count.dWrites, 0);
  assert.deepEqual(snapshot(scene), before, 'applied cables must be unchanged');
}));

test('skipped renders keep every applied path equal to a brute-force recompute', () => withScene({ racks: 16 }, (scene, dom) => {
  scene.place();
  for (let i = 0; i < 3; i++) scene.place();
  dom.resetCounts();
  const expected = bruteForcePaths(scene);
  const applied = appliedPaths(scene);
  assert.equal(applied.length, expected.length);
  assert.ok(applied.length >= 40, 'the large scene must carry a real wire layer');
  applied.forEach(({ group, d }, i) => {
    assert.equal(d, expected[i].d, group.dataset.scope + ' ' + group.dataset.from + '->' + group.dataset.to);
    // Hit testing must stay aligned with the visible cable.
    assert.equal(group.querySelector('.hit').getAttribute('d'), d);
    assert.equal(group.querySelector('.under').getAttribute('d'), d);
  });
  // The brute force itself reads layout; the skipped renders did not.
  assert.ok(dom.count.offsetReads > 0);
}));

test('visibility, channel boxes, bends and flags still force a remeasure', () => withScene({ racks: 4 }, (scene, dom) => {
  scene.place();
  const { view, visual } = scene;
  // Flags: hiding lines must apply the class through the next render.
  const key = [...view.cards.keys()].find(id => id.startsWith(scene.sends[0] + '/') &&
    !visual.get(id).lines);
  visual.toggle([key], 'lines');
  dom.resetCounts();
  scene.place();
  assert.ok(dom.count.offsetReads > 0, 'flag change must remeasure');
  const group = [...view.layer.querySelectorAll('.wire')].find(item =>
    key.startsWith(item.dataset.scope + '/' + item.dataset.from) ||
    key.startsWith(item.dataset.scope + '/' + item.dataset.to));
  assert.ok(group && group.classList.contains('fx-lines-hidden'));
  // Channel boxes: moving a send source moves its cable anchor.
  const before = snapshot(scene);
  scene.locations.in1.x += 120;
  dom.resetCounts();
  scene.place();
  assert.ok(dom.count.offsetReads > 0, 'channel box change must remeasure');
  const expected = bruteForcePaths(scene);
  assert.deepEqual(appliedPaths(scene).map(item => item.d), expected.map(item => item.d));
  assert.notDeepEqual(snapshot(scene), before, 'the anchor actually moved');
  // Bends: a knot changes the path and adds a handle.
  const wireGroup = view.layer.querySelectorAll('.wire').find(item => item.dataset.from !== 'src' && item.dataset.to !== 'out');
  assert.ok(wireGroup);
  const wireKey = visual.wire(wireGroup.dataset.scope, wireGroup.dataset);
  visual.bends.set(wireKey, [{ x: 320, y: 240 }]);
  dom.resetCounts();
  scene.place();
  assert.ok(dom.count.offsetReads > 0, 'bend change must remeasure');
  assert.equal(wireGroup.querySelector('.fx-knot').getAttribute('cx'), '320');
  assert.equal(wireGroup.querySelector('.fx-knot').getAttribute('cy'), '240');
  assert.deepEqual(appliedPaths(scene).map(item => item.d), bruteForcePaths(scene).map(item => item.d));
}));

test('a layout reset repositions cards and remeasures cables', () => withScene({ racks: 4 }, (scene, dom) => {
  scene.place();
  const before = snapshot(scene);
  dom.resetCounts();
  const changes = scene.view.place(scene.paths, scene.locations, scene.width, scene.height,
    scene.width + 400, scene.height + 200);
  assert.ok(changes instanceof Map);
  assert.ok(dom.count.offsetReads > 0, 'reset must remeasure');
  assert.notDeepEqual(snapshot(scene), before, 'new lane positions change anchors');
  assert.deepEqual(appliedPaths(scene).map(item => item.d), bruteForcePaths(scene).map(item => item.d));
  // Hidden cards: an enabled send missing from the trace (isolate) must
  // still flip visibility through every render.
  const isolated = scene.sends[0];
  scene.edge(isolated).enabled = true;
  const sendCards = [...scene.view.cards].filter(([key]) => key.split('/')[0] === isolated);
  assert.ok(sendCards.length > 0);
  dom.resetCounts();
  scene.view.place([], scene.locations, scene.width, scene.height, scene.width + 400, scene.height + 200);
  assert.ok(dom.count.offsetReads > 0, 'hiding must remeasure');
  assert.ok(sendCards.every(([, el]) => el.hidden), 'isolate render hides the send');
  // Restoring the paths unhides them and remeasures again.
  dom.resetCounts();
  scene.view.place(scene.paths, scene.locations, scene.width, scene.height, scene.width + 400, scene.height + 200);
  assert.ok(dom.count.offsetReads > 0, 'unhiding must remeasure');
  assert.ok(sendCards.every(([, el]) => !el.hidden));
}));

test('ordering and the changes map survive a skipped wire pass', () => withScene({ racks: 4 }, (scene, dom) => {
  const first = scene.place();
  const second = scene.place();
  assert.deepEqual([...second.keys()].sort(), [...first.keys()].sort());
  for (const value of second.values()) assert.equal(value.replace, true);
  // Bus sums stay positioned and ordered even while cables are skipped.
  const sums = [...scene.view.cards.keys()].length;
  assert.ok(sums > 0);
  const layerOrder = scene.board.childNodes.map(node => node.className || node.tagName);
  scene.place();
  assert.deepEqual(scene.board.childNodes.map(node => node.className || node.tagName), layerOrder,
    'board child order is untouched by the skip');
}));

test('a remount starts from a full redraw again', () => withScene({ racks: 4 }, (scene, dom) => {
  scene.place();
  scene.view.reset();
  dom.resetCounts();
  scene.place();
  assert.ok(dom.count.offsetReads > 0, 'reset() must force a full remeasure');
  assert.deepEqual(appliedPaths(scene).map(item => item.d), bruteForcePaths(scene).map(item => item.d));
}));
