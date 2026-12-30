// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { canvasModel } from '../apps/studio/canvas-model.mjs';
import { captureTemplate } from '../apps/studio/canvas-templates.mjs';
import { studioMix } from '../packages/routes/studio.mjs';
import { canvasId, createNode, emptyGraph, withRecorder } from '../packages/routes/workflow.mjs';

const add = (graph, kind, args = {}) => editCanvas(graph, 'add', [], { kind, ...args });
const node = (graph, id) => graph.nodes.find(n => n.id === id);

function chain(kinds) {
  const graph = emptyGraph();
  graph.links = [];
  let from = 'src';
  for (const kind of kinds) {
    const n = createNode(graph, kind, 100, 100);
    graph.nodes.push(n);
    graph.links.push({ from, to: n.id, port: 0 });
    from = n.id;
  }
  graph.links.push({ from, to: 'out', port: 0 });
  return graph;
}

function setup(racks, { allowed = () => true, positions = new Map() } = {}) {
  const model = { mix: studioMix(), positions };
  model.mix.racks = racks;
  let applied = 0;
  const edits = canvasModel({
    model, apply: fn => { fn(); applied++; }, recorder: { allowed }, openCard: () => false,
  });
  return { model, edits, applied: () => applied };
}

test('multi-source copy merges into one target in byScope order, excluding recorder and external wires', () => {
  const a = 'bus.A1', b = 'bus.A2', target = 'in1:A1';
  const graphA = withRecorder(chain(['gain', 'delay']));
  const graphB = chain(['highpass', 'gain']);
  const { model, edits, applied } = setup({
    [a]: graphA, [b]: graphB, [target]: chain(['gain']),
  });

  // The recorder tap alone is never a traveller.
  assert.equal(edits.change('copy', [a + '/rec']), false);
  // Interleaved keys: byScope order is bus.A2 first, then bus.A1.
  const keys = [b + '/n1', a + '/n1', b + '/n2', a + '/n2', a + '/rec'];
  assert.equal(edits.change('copy', keys), true);
  for (const bad of ['src','out','missing']) {
    assert.equal(edits.change('copy', [a+'/n1',b+'/'+bad]),false);
  }

  // A merged clipboard has no single upstream to keep, even for a matching path.
  assert.deepEqual(edits.upstream(a), []);
  const before = JSON.stringify(model.mix);
  assert.equal(edits.change('paste-inputs', [a]), false);
  assert.equal(JSON.stringify(model.mix), before);
  assert.equal(applied(), 0);

  const added = edits.change('paste', [target]);
  assert.deepEqual(added, [target + '/n2', target + '/n3', target + '/n4', target + '/n5']);
  assert.equal(applied(), 1);

  const mixed = model.mix.racks[target];
  assert.deepEqual(mixed.nodes.map(n => n.id), ['src', 'out', 'n1', 'n2', 'n3', 'n4', 'n5']);
  assert.deepEqual(mixed.nodes.slice(2).map(n => n.kind),
    ['gain', 'highpass', 'gain', 'gain', 'delay']);
  assert.equal(mixed.nodes.some(n => n.id === 'rec' || n.kind === 'recorder'), false);
  // Existing target wiring survives; each source keeps only its own internal cable.
  assert.deepEqual(mixed.links, [
    { from: 'src', to: 'n1', port: 0 },
    { from: 'n1', to: 'out', port: 0 },
    { from: 'n2', to: 'n3', port: 0 },
    { from: 'n4', to: 'n5', port: 0 },
  ]);
  // Every pasted node is a fresh processor instance.
  assert.notEqual(canvasId(node(mixed, 'n2')), canvasId(node(model.mix.racks[b], 'n1')));
  assert.notEqual(canvasId(node(mixed, 'n3')), canvasId(node(model.mix.racks[b], 'n2')));
  assert.notEqual(canvasId(node(mixed, 'n4')), canvasId(node(model.mix.racks[a], 'n1')));
  assert.notEqual(canvasId(node(mixed, 'n5')), canvasId(node(model.mix.racks[a], 'n2')));
  // Sources, including the bus recorder attachment, stay untouched.
  assert.ok(node(model.mix.racks[a], 'rec'));
  assert.equal(model.mix.racks[a].links.some(l => l.to === 'rec'), true);
});

test('single-path cross-target paste and same-path paste-inputs keep their safety rules', () => {
  const a = 'bus.A1', b = 'bus.A2', target = 'in1:A1';
  const { model, edits } = setup({
    [a]: chain(['gain', 'delay']), [b]: emptyGraph(), [target]: emptyGraph(),
  });
  assert.equal(edits.change('copy', [a + '/n1', a + '/n2']), true);

  assert.equal(edits.upstream(a).length, 1);
  assert.deepEqual(edits.upstream(b), []);
  const emptyTarget = JSON.stringify(model.mix.racks[b]);
  assert.equal(edits.change('paste-inputs', [b]), false);
  assert.equal(JSON.stringify(model.mix.racks[b]), emptyTarget);

  // Cross-target paste still creates fresh IDs and keeps only internal cables.
  assert.deepEqual(edits.change('paste', [b]), [b + '/n1', b + '/n2']);
  assert.deepEqual(model.mix.racks[b].links, [
    { from: 'src', to: 'out', port: 0 },
    { from: 'n1', to: 'n2', port: 0 },
  ]);

  // The source path is unchanged, so same-path paste-inputs still joins upstream.
  assert.deepEqual(edits.change('paste-inputs', [a]), [a + '/n3', a + '/n4']);
  const kept = model.mix.racks[a];
  assert.equal(kept.links.some(l => l.from === 'src' && l.to === 'n3'), true);
  assert.equal(kept.links.some(l => l.from === 'n3' && l.to === 'n4'), true);
  // A now differs from the copied snapshot: the same paste-inputs is refused.
  assert.equal(edits.change('paste-inputs', [a]), false);

  // A new copy binds to the current positions; another scene invalidates it.
  assert.equal(edits.change('copy', [a + '/n3']), true);
  model.positions = new Map();
  assert.deepEqual(edits.upstream(a), []);
  assert.equal(edits.change('paste-inputs', [a]), false);
});

test('recorder lock rejects the whole paste without partial modification', () => {
  const a = 'bus.A1', b = 'bus.A2', target = 'in1:A1';
  const { model, edits, applied } = setup({
    [a]: withRecorder(chain(['gain'])), [b]: chain(['highpass']), [target]: emptyGraph(),
  }, { allowed: scope => scope !== target });
  assert.equal(edits.change('copy', [a + '/n1', a + '/rec', b + '/n1']), true);
  const snapshot = JSON.stringify(model.mix);
  assert.equal(edits.change('paste', [target]), false);
  assert.equal(JSON.stringify(model.mix), snapshot);
  assert.equal(applied(), 0);
});

test('a multi-source paste over the capacity leaves no partial result', () => {
  const a = 'bus.A1', b = 'bus.A2', target = 'in1:A1';
  let full = emptyGraph();
  for (let i = 0; i < 15; i++) full = add(full, 'gain', { draft: true });
  const { model, edits, applied } = setup({
    [a]: chain(['gain']), [b]: chain(['highpass']), [target]: full,
  });
  assert.equal(edits.change('copy', [a + '/n1', b + '/n1']), true);
  const snapshot = JSON.stringify(model.mix);
  // The first part fits (16 effects), the second would exceed the limit.
  assert.equal(edits.change('paste', [target]), false);
  assert.equal(JSON.stringify(model.mix), snapshot);
  assert.equal(applied(), 0);
  assert.equal(model.mix.racks[target].nodes.length, full.nodes.length);
});

test('duplicate and template commands still transfer nodes after multi-source support', () => {
  const a = 'bus.A1';
  const { model, edits } = setup({ [a]: chain(['gain', 'delay']) });
  assert.deepEqual(edits.change('duplicate', [a + '/n1', a + '/n2']), [a + '/n3', a + '/n4']);
  assert.ok(node(model.mix.racks[a], 'n3') && node(model.mix.racks[a], 'n4'));
  assert.equal(model.mix.racks[a].links.some(l => l.from === 'n3' && l.to === 'n4'), true);

  const template = captureTemplate(chain(['gain', 'delay']), ['n1', 'n2'],
    [{ x: 0, y: 0 }, { x: 280, y: 0 }], 'Transfer pair');
  const inst = setup({ [a]: chain(['gain']) });
  const added = inst.edits.change('template', [a], { parts: [template] });
  assert.deepEqual(added, [a + '/n2', a + '/n3']);
  assert.deepEqual(node(inst.model.mix.racks[a], 'n2').kind, 'gain');
  assert.deepEqual(node(inst.model.mix.racks[a], 'n3').kind, 'delay');
  assert.equal(inst.model.mix.racks[a].links.some(l => l.from === 'n2' && l.to === 'n3'), true);
});
