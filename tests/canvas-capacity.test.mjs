// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic capacity checks for the single-canvas graph limits.
// 单层画布图容量的纯合成回归：无设备、无计时、无压力测试。
import assert from 'node:assert/strict';
import test from 'node:test';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { assignRacks, canvasId, compileGraph, editGraph, emptyGraph, validateGraph, withRecorder } from '../packages/routes/workflow.mjs';
import { loadScene, plan, saveScene, studioMix } from '../packages/routes/studio.mjs';

const add = (graph, kind, args = {}) => editCanvas(graph, 'add', [], { kind, ...args });
const node = (graph, id) => graph.nodes.find(n => n.id === id);
const effectIds = graph => graph.nodes
  .filter(n => !['source', 'output', 'recorder', 'note'].includes(n.kind))
  .map(n => n.id);
const delayKinds = new Set(['delay', 'dualEcho', 'shortIR', 'reverb', 'chorus', 'flanger']);
const noteColors = ['amber', 'mint', 'rose', 'blue'];

function chain(kinds, notes = 0, tag = '') {
  let graph = emptyGraph();
  for (const kind of kinds) graph = add(graph, kind);
  for (let i = 0; i < notes; i++) {
    graph = add(graph, 'note', { x: 120 + (i % 4) * 140, y: 120 + Math.floor(i / 4) * 90 });
    const note = graph.nodes.at(-1);
    note.text = `${tag} · 便签 ${i + 1}`;
    note.color = noteColors[i % noteColors.length];
  }
  return graph;
}

function denseMatrix(mix = studioMix(8, 8, true)) {
  assert.equal(mix.inputs.length, 8);
  assert.equal(mix.buses.length, 8);
  assert.equal(mix.edges.length, 64);
  // Every bus plus one send from each of the eight inputs into bus A1.
  const keys = [
    ...mix.buses.map(bus => bus.id),
    ...mix.edges.filter(edge => edge.destinationNode === mix.buses[0].id).map(edge => edge.id)
  ];
  assert.equal(keys.length, 16);
  assert.equal(new Set(keys).size, 16);
  const racks = {};
  for (const [index, key] of keys.entries()) {
    const kinds = index % 2 === 0
      ? ['highpass', 'eq', 'delay', 'gain']
      : ['gain', 'compressor', 'lowpass', 'limiter'];
    racks[key] = chain(kinds, 12, key);
  }
  return { mix, keys, racks };
}

function countGraphs(graphs) {
  let effects = 0, notes = 0, delays = 0;
  for (const graph of Object.values(graphs)) {
    validateGraph(graph);
    for (const item of graph.nodes) {
      if (item.kind === 'note') notes++;
      else if (!['source', 'output', 'recorder'].includes(item.kind)) {
        effects++;
        if (delayKinds.has(item.kind)) delays++;
      }
    }
  }
  return { effects, notes, delays };
}

test('8x8 matrix holds 16 chains of 64 processors, 8 delays and 12 notes each / 8x8 矩阵满载与注释', () => {
  const { mix, racks } = denseMatrix();
  const supplied = structuredClone(racks);
  assignRacks(mix, racks);
  assert.deepEqual(racks, supplied, 'assignment leaves supplied rack graphs untouched');

  const compiled = plan(mix);
  assert.equal(compiled.racks.length, 16);
  assert.equal(compiled.racks.reduce((sum, row) => sum + row[2].length, 0), 64);
  assert.ok(compiled.racks.every(row => row[2].length === 4));
  assert.ok(compiled.racks.every(row => row[2].every(step => step[0] !== 'note')));
  assert.deepEqual(countGraphs(mix.racks), { effects: 64, notes: 192, delays: 8 });
  assert.equal(Object.keys(mix.racks).length, 16);
});

test('dense matrix budgets reject extra processors, racks and delays atomically / 超大图预算原子拒绝', () => {
  const { mix, keys, racks } = denseMatrix();
  assignRacks(mix, racks);
  const beforePlan = plan(mix);
  const beforeRacks = structuredClone(mix.racks);

  // A 65th processor in an existing chain is rejected even with notes and bypass.
  const extra = chain(['highpass', 'eq', 'delay', 'gain', 'gain'], 12, 'overflow');
  node(extra, 'n5').bypass = true;
  assert.throws(() => assignRacks(mix, { ...mix.racks, [keys[0]]: extra }));
  assert.deepEqual(plan(mix), beforePlan);
  assert.deepEqual(mix.racks, beforeRacks);

  // A 9th delay cannot hide behind node or whole-graph bypass at the 64 budget.
  const nine = chain(['delay', 'compressor', 'lowpass', 'limiter'], 12, 'delay-9');
  node(nine, 'n1').bypass = true;
  nine.bypass = true;
  assert.throws(() => assignRacks(mix, { ...mix.racks, [keys[1]]: nine }));
  assert.deepEqual(plan(mix), beforePlan);
  assert.deepEqual(mix.racks, beforeRacks);

  // A seventeenth chain is rejected even when the total processor count fits.
  const fresh = studioMix(8, 8, true);
  const one = chain(['gain']);
  const seventeen = Object.fromEntries(fresh.edges.slice(0, 17).map(edge => [edge.id, one]));
  assert.throws(() => assignRacks(fresh, seventeen));
  assert.equal(fresh.racks, undefined);
  assert.deepEqual(plan(fresh).racks, undefined);
});

test('a fully loaded graph edits and copies cleanly while over-limit edits fail atomically / 满载编辑与复制', () => {
  const kinds = ['highpass', 'lowpass', 'eq', 'compressor', 'gate', 'deesser', 'denoise', 'softclip',
    'gain', 'pan', 'width', 'mono', 'swap', 'invert', 'delay', 'reverb'];
  const full = chain(kinds, 12, 'full');
  assert.equal(full.nodes.length, 30);
  assert.equal(full.links.length, 17);
  assert.equal(compileGraph(full).length, 16);
  const before = structuredClone(full);
  const effects = effectIds(full);
  assert.equal(effects.length, 16);

  // Valid node and graph bypass/mute round trips retain the original dry/wet result.
  const bypassed = editCanvas(full, 'bypass', effects);
  assert.ok(effects.every(id => node(bypassed, id).bypass === true));
  assert.deepEqual(compileGraph(bypassed), []);
  const restored = editCanvas(bypassed, 'enable', effects);
  assert.deepEqual(compileGraph(restored), compileGraph(full));
  const dry = editCanvas(full, 'chain');
  assert.equal(dry.bypass, true);
  assert.equal(dry.guardBypass, true);
  assert.deepEqual(compileGraph(dry), []);
  assert.deepEqual(compileGraph(editCanvas(dry, 'chain')), compileGraph(full));
  const muted = editCanvas(full, 'mute', [effects[0]]);
  assert.deepEqual(compileGraph(muted), [['silence', 0, 0]]);
  assert.deepEqual(compileGraph(editCanvas(muted, 'unmute', [effects[0]])), compileGraph(full));

  // An editGraph copy keeps processor identity; the source stays byte-for-byte intact.
  const copy = editGraph(full);
  assert.deepEqual(copy, before);
  for (const id of effects) assert.equal(canvasId(node(copy, id)), canvasId(node(full, id)));

  // Pasting all 16 effects and 12 notes into a fresh graph is valid and attached.
  const target = emptyGraph();
  const targetBefore = structuredClone(target);
  const ids = full.nodes.filter(n => !['source', 'output'].includes(n.kind)).map(n => n.id);
  const pasted = editCanvas(target, 'paste', [], { source: full, ids, after: 'src' });
  assert.equal(pasted.nodes.length, 30);
  assert.equal(pasted.links.length, 17);
  assert.equal(compileGraph(pasted).length, 16);
  assert.deepEqual(compileGraph(pasted), compileGraph(full));
  assert.equal(pasted.nodes.filter(n => n.kind === 'note').length, 12);
  const sourceInstances = new Set(effects.map(id => canvasId(node(full, id))));
  for (const id of effectIds(pasted)) assert.ok(!sourceInstances.has(canvasId(node(pasted, id))));
  assert.deepEqual(target, targetBefore);
  assert.deepEqual(full, before);

  // Deleting one effect opens a slot; the 12-note cap still rejects another note.
  const room = editCanvas(full, 'delete', [effects[0]]);
  assert.equal(room.nodes.length, 29);
  assert.equal(compileGraph(room).length, 15);
  const refilled = add(room, 'gain');
  assert.equal(refilled.nodes.length, 30);
  assert.equal(compileGraph(refilled).length, 16);
  assert.equal(validateGraph(refilled), true);
  assert.throws(() => add(room, 'note'));

  // 16 effects, 12 notes and one recorder hit the 31-node ceiling exactly.
  const tapped = withRecorder(full);
  assert.equal(tapped.nodes.length, 31);
  assert.equal(tapped.links.length, 18);
  assert.equal(validateGraph(tapped), true);
  assert.deepEqual(compileGraph(tapped), compileGraph(full));
  assert.throws(() => add(tapped, 'gain'));

  // Over-limit add and paste reject without changing the full source.
  assert.throws(() => add(full, 'gain'));
  assert.throws(() => add(full, 'note'));
  assert.throws(() => editCanvas(full, 'paste', [], { source: full, ids: ['n1'] }));
  assert.deepEqual(full, before);
});

test('dense matrix bypass boundaries and scene round trips keep the plan bounded / 满载旁路与场景边界', () => {
  const { mix, keys, racks } = denseMatrix();
  const supplied = structuredClone(racks);
  assignRacks(mix, racks);
  assert.equal(plan(mix).racks.length, 16);

  const oneDry = { ...mix.racks, [keys[0]]: editCanvas(mix.racks[keys[0]], 'chain') };
  assignRacks(mix, oneDry);
  const partial = plan(mix);
  assert.equal(partial.racks.length, 15);
  assert.equal(partial.racks.reduce((sum, row) => sum + row[2].length, 0), 60);
  for (const key of keys.slice(1)) {
    assert.deepEqual(compileGraph(mix.racks[key]), compileGraph(racks[key]));
  }

  const allDry = Object.fromEntries(keys.map(key => [key, editCanvas(racks[key], 'chain')]));
  assignRacks(mix, allDry);
  assert.equal(plan(mix).racks, undefined);
  assert.equal(Object.keys(mix.racks).length, 16);
  assert.deepEqual(countGraphs(mix.racks), { effects: 64, notes: 192, delays: 8 });

  // Bypassing every chain does not allow a 65th processor or a 9th delay.
  const tooMany = chain(['highpass', 'eq', 'delay', 'gain', 'gain'], 12, 'dry-overflow');
  tooMany.bypass = true;
  assert.throws(() => assignRacks(mix, { ...mix.racks, [keys[0]]: tooMany }));
  assert.equal(plan(mix).racks, undefined);
  assert.deepEqual(racks, supplied);

  // A dense non-probe matrix round-trips through one scene without losing racks.
  const sceneMix = studioMix(8, 8);
  assignRacks(sceneMix, supplied);
  const before = plan(sceneMix);
  const loaded = loadScene(saveScene(sceneMix, 'Dense 8x8'));
  assert.deepEqual(loaded.racks, sceneMix.racks);
  assert.deepEqual(plan(loaded), before);
  assert.equal(before.racks.length, 16);
  assert.equal(before.racks.reduce((sum, row) => sum + row[2].length, 0), 64);
});
