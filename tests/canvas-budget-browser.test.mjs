// SPDX-License-Identifier: AGPL-3.0-only
// Fixture-legality checks for the browser render-budget benchmark.
// 浏览器渲染预算基准的场景合法性检查：纯 Node，无浏览器、无设备、无音频。
//
// The browser entry (tests/desktop/browser.mjs --canvas-render-budget-browser)
// mounts the production canvas modules on the scenes built here. These checks
// keep the fixture inside the production caps and prove the validators still
// reject the oversized shapes the legacy Node shim uses, so an illegal scene
// can never leak into the browser benchmark.
import assert from 'node:assert/strict';
import test from 'node:test';
import { emptyGraph, rackPlan } from '../packages/routes/workflow.mjs';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { loadScene, readScenes, saveScene, studioMix } from '../packages/routes/studio.mjs';
import {
  DELAY_FAMILY, NOTES_PER_RACK, budgetScene, kindsFor, validateBudgetScene
} from './canvas-budget-browser-scene.mjs';
import { fixtureFacts } from './desktop/canvas_budget_checks.mjs';

function delayRack(count) {
  let graph = emptyGraph();
  for (let i = 0; i < count; i++) graph = editCanvas(graph, 'add', [], { kind: 'delay' });
  return graph;
}

test('budget: every size passes rackPlan, saveScene, loadScene and readScenes', () => {
  const expected = { 4: [16, 1], 8: [32, 1], 16: [64, 2] };
  for (const size of [4, 8, 16]) {
    const scene = budgetScene(size);
    const result = validateBudgetScene(scene);
    assert.equal(result.processors, expected[size][0], 'processor count');
    assert.equal(result.delays, expected[size][1], 'delay-family count');
    assert.equal(result.plans.length, size);
    assert.equal(scene.sends.length, size);
    assert.equal([...scene.racks.values()].flatMap(graph => graph.nodes)
      .filter(node => node.kind === 'note').length, size * NOTES_PER_RACK);
    for (const graph of scene.racks.values()) {
      assert.ok(graph.nodes.length <= 31 && graph.links.length <= 34);
    }
  }
});

test('budget: kind selection keeps the delay cap reachable at 16 racks', () => {
  for (let index = 0; index < 16; index++) {
    const kinds = kindsFor(index);
    assert.equal(kinds.filter(kind => DELAY_FAMILY.includes(kind)).length, index % 8 === 0 ? 1 : 0);
    assert.ok(!kinds.includes('delay') || index % 8 === 0);
  }
  assert.ok(2 * Math.ceil(16 / 8) <= 8, 'the fixture stays below the 8-delay cap');
});

test('budget: the oversized legacy shim shape is rejected', () => {
  const mix = studioMix(8, 8);
  const scopes = mix.edges.slice(0, 18).map(item => item.id);
  const racks = Object.fromEntries(scopes.map(id => [id, delayRack(1)]));
  assert.throws(() => rackPlan({ ...mix, racks }), /Invalid effect graph/,
    '18 racks with one delay each exceed the rack cap');
  const nine = Object.fromEntries(mix.edges.slice(0, 3).map(id => [id, delayRack(3)]));
  assert.throws(() => rackPlan({ ...mix, racks: nine }), /Invalid effect graph/,
    '9 delay-family processors exceed the delay cap');
});

test('budget: the per-rack note cap is rejected', () => {
  const mix = studioMix(8, 8);
  let graph = emptyGraph();
  for (let i = 0; i < 12; i++) {
    graph = editCanvas(graph, 'add', [], { kind: 'note', x: 120, y: 120 });
    graph.nodes.at(-1).text = 'note ' + i;
  }
  assert.throws(() => editCanvas(graph, 'add', [], { kind: 'note', x: 120, y: 120 }),
    /Invalid effect graph/, 'the 13th note is rejected at edit time');
  // A hand-built graph that bypasses the edit guard must fail rackPlan too.
  graph.nodes.push({ id: 'n13', kind: 'note', x: 200, y: 200, values: [], bypass: false, text: 'extra' });
  assert.throws(() => rackPlan({ ...mix, racks: { [mix.edges[0].id]: graph } }),
    /Invalid effect graph/, '13 notes exceed the 12-note rack cap');
});

test('budget: loadScene rejects over-cap racks and readScenes drops them', () => {
  const scene = budgetScene(4);
  const valid = validateBudgetScene(scene);
  assert.equal(valid.plans.length, 4);
  const saved = saveScene({ ...structuredClone(scene.mix), racks: Object.fromEntries(scene.racks) }, 'Bench');
  const mix = studioMix(8, 8);
  const scopes = mix.edges.slice(0, 17).map(item => item.id);
  const racks = Object.fromEntries(scopes.map(id => [id, delayRack(1)]));
  assert.throws(() => loadScene({ ...saved, racks }), /Invalid effect graph/,
    '17 racks must fail scene load');
  assert.deepEqual(readScenes(JSON.stringify([{ ...saved, racks }])), [],
    'readScenes must drop an unloadable scene');
});

test('budget: the driver fixture facts hold for every size before serialization', () => {
  // Imports the browser driver itself, so its dependency path and the pure
  // Node fixture validation run before any Chrome session.
  for (const size of [4, 8, 16]) {
    const facts = fixtureFacts(budgetScene(size));
    assert.equal(facts.target.node, 'n2', 'the drag target is the middle real DSP');
    assert.equal(facts.channel, 'in1', 'the channel trigger is the first send source');
    assert.deepEqual(facts.expectedRows, [
      { scope: 'in1:A1', from: 'src', to: 'n1', port: '0' },
      { scope: 'in1:A2', from: 'src', to: 'n1', port: '0' }
    ], 'the channel move affects exactly its two source-anchored rows');
  }
});

test('budget: the serialized fixture stays inside the storage bound', () => {
  const scene = budgetScene(16);
  const saved = saveScene({ ...structuredClone(scene.mix), racks: Object.fromEntries(scene.racks) }, 'Bench 16');
  const raw = JSON.stringify([saved]);
  assert.ok(raw.length <= 1500000, 'readScenes storage bound');
  assert.equal(readScenes(raw).length, 1);
});
