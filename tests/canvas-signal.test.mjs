// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { compileGraph, createNode, emptyGraph, processorId, validateGraph } from '../packages/routes/workflow.mjs';

function add(graph, kind, x = 100, y = 100) {
  const node = createNode(graph, kind, x, y);
  graph.nodes.push(node);
  return node;
}

function chain(kinds) {
  const graph = emptyGraph();
  graph.links = [];
  let from = 'src';
  for (const kind of kinds) {
    const node = add(graph, kind);
    graph.links.push({ from, to: node.id, port: 0 });
    from = node.id;
  }
  graph.links.push({ from, to: 'out', port: 0 });
  return graph;
}

test('mute closes one branch of a multi-branch merge while bypass removes the other branch', () => {
  const graph = emptyGraph();
  graph.links = [];
  const hp = add(graph, 'highpass');
  const rev = add(graph, 'reverb');
  const mix = add(graph, 'mix');
  graph.links.push(
    { from: 'src', to: hp.id, port: 0 },
    { from: hp.id, to: mix.id, port: 0 },
    { from: 'src', to: rev.id, port: 0 },
    { from: rev.id, to: mix.id, port: 1 },
    { from: mix.id, to: 'out', port: 0 },
  );
  assert.deepEqual(compileGraph(graph), [
    ['highpass', 0, 0, 80],
    ['reverb', 0, 0, 54, 55, 18],
    ['mix', 1, 2, -6, -6],
  ]);

  hp.muted = true;
  assert.deepEqual(compileGraph(graph), [
    ['reverb', 0, 0, 54, 55, 18],
    ['mix', 0, 1, -60, -6],
  ]);
  hp.muted = false;

  mix.bypass = true;
  assert.deepEqual(compileGraph(graph), [['highpass', 0, 0, 80]]);
  rev.muted = true;
  assert.deepEqual(compileGraph(graph), [['highpass', 0, 0, 80]]);
  rev.muted = false;

  mix.muted = true;
  assert.deepEqual(compileGraph(graph), [['silence', 0, 0]]);
  mix.bypass = true;
  assert.deepEqual(compileGraph(graph), [['silence', 0, 0]]);
});

test('bypass routes dry input through downstream nodes while mute closes even a bypassed node', () => {
  const graph = chain(['gain', 'reverb']);
  const gain = graph.nodes.find(node => node.kind === 'gain');
  const rev = graph.nodes.find(node => node.kind === 'reverb');
  gain.values[0] = -60;
  assert.deepEqual(compileGraph(graph), [['silence', 0, 0]]);

  gain.bypass = true;
  assert.deepEqual(compileGraph(graph), [['reverb', 0, 0, 54, 55, 18]]);
  gain.muted = true;
  assert.deepEqual(compileGraph(graph), [['silence', 0, 0]]);

  gain.muted = false;
  rev.bypass = true;
  assert.deepEqual(compileGraph(graph), []);
  graph.bypass = true;
  assert.deepEqual(compileGraph(graph), []);
});

test('missing inputs never fall back to dry sound and only a wired mixer branch survives', () => {
  const graph = emptyGraph();
  graph.links = [];
  const gain = add(graph, 'gain');
  graph.links.push({ from: gain.id, to: 'out', port: 0 });
  assert.deepEqual(compileGraph(graph), [['silence', 0, 0]]);

  const mixed = emptyGraph();
  mixed.links = [];
  const branch = add(mixed, 'gain');
  const mix = add(mixed, 'mix');
  mixed.links.push(
    { from: 'src', to: branch.id, port: 0 },
    { from: branch.id, to: mix.id, port: 1 },
    { from: mix.id, to: 'out', port: 0 },
  );
  assert.equal(mixed.links.some(link => link.to === mix.id && link.port === 0), false);
  assert.deepEqual(compileGraph(mixed), [
    ['gain', 0, 0, 0],
    ['mix', 0, 1, -60, -6],
  ]);

  branch.muted = true;
  assert.deepEqual(compileGraph(mixed), [['silence', 0, 0]]);
});

test('batch mute, unmute, bypass and enable update every selected node without touching others', () => {
  const graph = chain(['gain', 'highpass', 'lowpass']);
  const [gain, hp, lp] = graph.nodes.filter(node => node.kind !== 'source' && node.kind !== 'output');

  const muted = editCanvas(graph, 'mute', [gain.id, lp.id]);
  assert.equal(muted.nodes.find(node => node.id === gain.id).muted, true);
  assert.equal(muted.nodes.find(node => node.id === hp.id).muted, undefined);
  assert.equal(muted.nodes.find(node => node.id === lp.id).muted, true);
  assert.equal(Object.hasOwn(graph.nodes.find(node => node.id === gain.id), 'muted'), false);

  const unmuted = editCanvas(muted, 'unmute', [gain.id, lp.id]);
  assert.equal(unmuted.nodes.find(node => node.id === gain.id).muted, false);
  assert.equal(unmuted.nodes.find(node => node.id === lp.id).muted, false);

  const bypassed = editCanvas(graph, 'bypass', [gain.id, hp.id]);
  assert.equal(bypassed.nodes.find(node => node.id === gain.id).bypass, true);
  assert.equal(bypassed.nodes.find(node => node.id === hp.id).bypass, true);
  assert.equal(bypassed.nodes.find(node => node.id === lp.id).bypass, false);

  const enabled = editCanvas(bypassed, 'enable', [gain.id, hp.id]);
  assert.equal(enabled.nodes.find(node => node.id === gain.id).bypass, false);
  assert.equal(enabled.nodes.find(node => node.id === hp.id).bypass, false);
});

test('batch delete bridges linear runs regardless of selection order but deleting a junction disconnects it', () => {
  const graph = chain(['gain', 'highpass', 'lowpass', 'gain']);
  const [first, hp, lp, last] = graph.nodes.filter(node => node.kind !== 'source' && node.kind !== 'output');
  last.values[0] = -3;

  const bridged = editCanvas(graph, 'delete', [first.id, lp.id]);
  assert.equal(validateGraph(bridged), true);
  assert.deepEqual(bridged.nodes.map(node => node.id), ['src', 'out', hp.id, last.id]);
  assert.deepEqual(bridged.links, [
    { from: 'src', to: hp.id, port: 0 },
    { from: hp.id, to: last.id, port: 0 },
    { from: last.id, to: 'out', port: 0 },
  ]);
  assert.deepEqual(compileGraph(bridged), [
    ['highpass', 0, 0, 80],
    ['gain', 1, 0, -3],
  ]);

  const merged = emptyGraph();
  merged.links = [];
  const left = add(merged, 'gain');
  const right = add(merged, 'highpass');
  const mix = add(merged, 'mix');
  merged.links.push(
    { from: 'src', to: left.id, port: 0 },
    { from: 'src', to: right.id, port: 0 },
    { from: left.id, to: mix.id, port: 0 },
    { from: right.id, to: mix.id, port: 1 },
    { from: mix.id, to: 'out', port: 0 },
  );
  const cut = editCanvas(merged, 'delete', [mix.id]);
  assert.equal(validateGraph(cut), true);
  assert.deepEqual(cut.links, [
    { from: 'src', to: left.id, port: 0 },
    { from: 'src', to: right.id, port: 0 },
  ]);
  assert.deepEqual(compileGraph(cut), [['silence', 0, 0]]);
});

test('failed edits leave the original graph and processor identity intact', () => {
  const graph = chain(['gain', 'highpass']);
  const note = add(graph, 'note');
  note.text = 'local note';
  const gain = graph.nodes.find(node => node.kind === 'gain');
  const before = JSON.stringify(graph);
  const identity = processorId(gain);

  const edited = editCanvas(graph, 'bypass', [gain.id]);
  assert.notEqual(edited, graph);
  assert.equal(edited.nodes.find(node => node.id === gain.id).bypass, true);
  assert.equal(graph.nodes.find(node => node.id === gain.id).bypass, false);
  assert.equal(processorId(edited.nodes.find(node => node.id === gain.id)), identity);

  assert.throws(() => editCanvas(graph, 'mute', [gain.id, gain.id]));
  assert.throws(() => editCanvas(graph, 'bypass', ['missing']));
  assert.throws(() => editCanvas(graph, 'delete', [gain.id, gain.id]));
  assert.throws(() => editCanvas(graph, 'mute', [note.id]));
  assert.throws(() => editCanvas(graph, 'unlink', [], { from: 'src', to: 'missing' }));
  assert.throws(() => editCanvas(graph, 'unknown'));
  assert.equal(JSON.stringify(graph), before);
  assert.equal(processorId(graph.nodes.find(node => node.id === gain.id)), identity);
});

test('feedback loops, self-links and illegal ports are rejected without mutating the graph', () => {
  const graph = chain(['gain', 'highpass']);
  const [gain, hp] = graph.nodes.filter(node => node.kind !== 'source' && node.kind !== 'output');
  const before = JSON.stringify(graph);

  assert.throws(() => editCanvas(graph, 'link', [], { from: hp.id, to: gain.id, port: 0 }), /Cycle|Invalid effect graph/);
  assert.throws(() => editCanvas(graph, 'link', [], { from: gain.id, to: gain.id, port: 0 }), /Invalid effect graph/);
  assert.throws(() => editCanvas(graph, 'link', [], { from: 'src', to: hp.id, port: 1 }), /Invalid effect graph/);
  assert.equal(JSON.stringify(graph), before);

  const unlinked = editCanvas(graph, 'unlink', [], { from: 'src', to: gain.id });
  assert.deepEqual(unlinked.links, [
    { from: gain.id, to: hp.id, port: 0 },
    { from: hp.id, to: 'out', port: 0 },
  ]);
  assert.deepEqual(compileGraph(unlinked), [['silence', 0, 0]]);
});

test('complex nested branches distinguish branch mute, mixer bypass and full closure', () => {
  const graph = emptyGraph();
  graph.links = [];
  const hp = add(graph, 'highpass');
  const gain = add(graph, 'gain');
  gain.values[0] = -6;
  const rev = add(graph, 'reverb');
  const m1 = add(graph, 'mix');
  const gain2 = add(graph, 'gain');
  gain2.values[0] = -3;
  const delay = add(graph, 'delay');
  const lp = add(graph, 'lowpass');
  const m2 = add(graph, 'mix');
  graph.links.push(
    { from: 'src', to: hp.id, port: 0 },
    { from: hp.id, to: gain.id, port: 0 },
    { from: 'src', to: rev.id, port: 0 },
    { from: gain.id, to: m1.id, port: 0 },
    { from: rev.id, to: m1.id, port: 1 },
    { from: m1.id, to: gain2.id, port: 0 },
    { from: 'src', to: delay.id, port: 0 },
    { from: delay.id, to: lp.id, port: 0 },
    { from: gain2.id, to: m2.id, port: 0 },
    { from: lp.id, to: m2.id, port: 1 },
    { from: m2.id, to: 'out', port: 0 },
  );
  const base = compileGraph(graph);
  assert.equal(base.length, 8);
  assert.deepEqual(
    [...new Set(base.map(row => row[0]))].sort(),
    ['delay', 'gain', 'highpass', 'lowpass', 'mix', 'reverb'],
  );

  const mutedRev = editCanvas(graph, 'mute', [rev.id]);
  const planRev = compileGraph(mutedRev);
  assert.equal(planRev.length, 7);
  assert.equal(planRev.some(row => row[0] === 'reverb'), false);
  const firstMix = planRev.find(row => row[0] === 'mix' && row.at(-1) === -60);
  assert.ok(firstMix);
  assert.equal(firstMix.at(-2), -6);

  const mutedMix = editCanvas(mutedRev, 'mute', [m1.id]);
  const planMix = compileGraph(mutedMix);
  assert.deepEqual(planMix.map(row => row[0]).sort(), ['delay', 'lowpass', 'mix']);
  assert.deepEqual(planMix.find(row => row[0] === 'mix').slice(-2), [-60, -6]);

  const closed = editCanvas(mutedMix, 'mute', [delay.id]);
  assert.deepEqual(compileGraph(closed), [['silence', 0, 0]]);

  const bypassed = editCanvas(graph, 'bypass', [m1.id]);
  const planBypass = compileGraph(bypassed);
  assert.equal(planBypass.length, 6);
  assert.equal(planBypass.some(row => row[0] === 'reverb'), false);
  assert.deepEqual(planBypass.map(row => row[0]).sort(), ['delay', 'gain', 'gain', 'highpass', 'lowpass', 'mix']);
});
