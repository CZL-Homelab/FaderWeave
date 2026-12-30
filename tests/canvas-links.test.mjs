// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { canvasModel } from '../apps/studio/canvas-model.mjs';
import { studioMix } from '../packages/routes/studio.mjs';
import { canvasId, compileGraph, createNode, emptyGraph, makePreset, validateGraph, withRecorder } from '../packages/routes/workflow.mjs';

const add = (graph, kind, args = {}) => editCanvas(graph, 'add', [], { kind, ...args });
const node = (graph, id) => graph.nodes.find(n => n.id === id);
const input = (graph, to, port = 0) => graph.links.find(l => l.to === to && l.port === port);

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

test('draft add creates a fully detached node and preserves the original signal', () => {
  const graph = chain(['gain', 'highpass']);
  const before = structuredClone(graph);
  const signal = compileGraph(graph);

  const draft = add(graph, 'reverb', { draft: true, x: 33, y: 44 });
  const added = node(draft, 'n3');
  assert.equal(added.kind, 'reverb');
  assert.deepEqual([added.x, added.y], [33, 44]);
  assert.equal(draft.links.some(link => link.from === 'n3' || link.to === 'n3'), false);
  assert.deepEqual(draft.links, graph.links);
  assert.deepEqual(draft.nodes.slice(0, -1), graph.nodes);
  assert.deepEqual(compileGraph(draft), signal);
  assert.equal(validateGraph(draft), true);
  assert.deepEqual(graph, before);

  assert.throws(() => add(graph, 'delay', { draft: true, after: 'n1', to: 'n2' }));
  assert.throws(() => editCanvas(graph, 'move-link', [], {
    oldFrom: 'src', oldTo: 'n2', from: 'n1', to: 'out',
  }));
  assert.deepEqual(graph, before);
});

test('branchFrom adds a new branch from src or a processor without changing existing cables', () => {
  const graph = chain(['gain']);
  const originalLinks = structuredClone(graph.links);
  const signal = compileGraph(graph);

  const fromSource = add(graph, 'reverb', { branchFrom: 'src' });
  assert.equal(input(fromSource, 'n2', 0).from, 'src');
  assert.deepEqual(fromSource.links.slice(0, originalLinks.length), originalLinks);
  assert.equal(fromSource.links.length, originalLinks.length + 1);
  assert.deepEqual(compileGraph(fromSource), signal);
  assert.equal(validateGraph(fromSource), true);

  const fromNode = add(fromSource, 'delay', { branchFrom: 'n1' });
  assert.equal(input(fromNode, 'n3', 0).from, 'n1');
  assert.deepEqual(fromNode.links.slice(0, fromSource.links.length), fromSource.links);
  assert.equal(fromNode.links.length, fromSource.links.length + 1);
  assert.deepEqual(compileGraph(fromNode), signal);
  assert.deepEqual(graph.links, originalLinks);

  const before = structuredClone(fromNode);
  assert.throws(() => add(fromNode, 'gain', { branchFrom: 'missing' }));
  assert.throws(() => add(fromNode, 'gain', { branchFrom: 'out' }));
  assert.throws(() => add(fromNode, 'note', { branchFrom: 'src' }));
  assert.throws(() => add(fromNode, 'gain', { branchFrom: 'src', after: 'n1' }));
  assert.throws(() => add(fromNode, 'gain', { branchFrom: 'src', to: 'n2' }));
  assert.deepEqual(fromNode, before);
});

test('explicit after and to plus port insertion still reroute only the requested path', () => {
  const graph = chain(['gain', 'highpass']);

  const after = add(graph, 'reverb', { after: 'n1', x: 25, y: 76 });
  assert.equal(input(after, 'n1', 0).from, 'src');
  assert.equal(input(after, 'n3', 0).from, 'n1');
  assert.equal(input(after, 'n2', 0).from, 'n3');
  assert.equal(input(after, 'out', 0).from, 'n2');
  assert.deepEqual([node(after, 'n3').x, node(after, 'n3').y], [25, 76]);
  assert.deepEqual(compileGraph(after), [
    ['gain', 0, 0, 0],
    ['reverb', 1, 0, 54, 55, 18],
    ['highpass', 2, 0, 80],
  ]);

  const port = add(after, 'delay', { to: 'n2', port: 0, x: 11, y: 22 });
  assert.equal(input(port, 'n4', 0).from, 'n3');
  assert.equal(input(port, 'n2', 0).from, 'n4');
  assert.equal(input(port, 'n1', 0).from, 'src');
  assert.equal(input(port, 'out', 0).from, 'n2');
  assert.deepEqual([node(port, 'n4').x, node(port, 'n4').y], [11, 22]);
  assert.equal(validateGraph(port), true);
});

test('move-link atomically replaces the old cable and rejects a stale old line', () => {
  const graph = chain(['gain', 'highpass']);
  const before = structuredClone(graph);

  const moved = editCanvas(graph, 'move-link', [], {
    oldTo: 'n2', oldPort: 0, from: 'src', to: 'n2', port: 0,
  });
  assert.equal(input(moved, 'n2', 0).from, 'src');
  assert.equal(moved.links.some(l => l.from === 'n1' && l.to === 'n2'), false);
  assert.equal(input(moved, 'n1', 0).from, 'src');
  assert.equal(input(moved, 'out', 0).from, 'n2');
  assert.deepEqual(compileGraph(moved), [['highpass', 0, 0, 80]]);
  assert.deepEqual(graph, before);

  const draft = add(graph, 'reverb', { draft: true });
  const vacated = editCanvas(draft, 'move-link', [], {
    oldTo: 'n2', oldPort: 0, from: 'n1', to: 'n3', port: 0,
  });
  assert.equal(input(vacated, 'n2', 0), undefined);
  assert.equal(input(vacated, 'n3', 0).from, 'n1');
  assert.equal(input(vacated, 'out', 0).from, 'n2');
  assert.deepEqual(compileGraph(vacated), [['silence', 0, 0]]);
  assert.throws(() => editCanvas(vacated, 'move-link', [], {
    oldTo: 'n2', oldPort: 0, from: 'n1', to: 'out', port: 0,
  }));
  assert.deepEqual(graph, before);
  assert.deepEqual(compileGraph(draft), compileGraph(graph));
});

test('move-link preserves Mix A/B ports and refuses to overwrite an occupied port', () => {
  let graph = emptyGraph();
  graph.links = [];
  graph = add(graph, 'gain', { draft: true });
  graph = add(graph, 'highpass', { draft: true });
  graph = add(graph, 'mix', { draft: true });
  for (const link of [
    { from: 'src', to: 'n1', port: 0 },
    { from: 'src', to: 'n2', port: 0 },
    { from: 'n1', to: 'n3', port: 0 },
    { from: 'n2', to: 'n3', port: 1 },
    { from: 'n3', to: 'out', port: 0 },
  ]) graph = editCanvas(graph, 'link', [], link);
  const before = structuredClone(graph);

  const movedB = editCanvas(graph, 'move-link', [], {
    oldTo: 'n3', oldPort: 1, from: 'src', to: 'n3', port: 1,
  });
  assert.equal(input(movedB, 'n3', 0).from, 'n1');
  assert.equal(input(movedB, 'n3', 1).from, 'src');
  assert.equal(movedB.links.length, graph.links.length);
  assert.deepEqual(compileGraph(movedB), [['gain', 0, 0, 0], ['mix', 1, 0, -6, -6]]);
  assert.deepEqual(graph, before);

  const movedSnapshot = structuredClone(movedB);
  assert.throws(() => editCanvas(movedB, 'move-link', [], {
    oldTo: 'n3', oldPort: 0, from: 'n1', to: 'n3', port: 1,
  }));
  assert.throws(() => editCanvas(movedB, 'move-link', [], {
    oldTo: 'n3', oldPort: 1, from: 'src', to: 'n3', port: 0,
  }));
  assert.deepEqual(movedB, movedSnapshot);
  assert.equal(input(movedB, 'n3', 0).from, 'n1');
  assert.equal(input(movedB, 'n3', 1).from, 'src');

  let one = emptyGraph();
  one.links = [];
  one = add(one, 'gain', { draft: true });
  one = add(one, 'mix', { draft: true });
  one = add(one, 'highpass', { draft: true });
  for (const link of [
    { from: 'src', to: 'n1', port: 0 },
    { from: 'src', to: 'n3', port: 0 },
    { from: 'n1', to: 'n2', port: 0 },
    { from: 'n2', to: 'out', port: 0 },
  ]) one = editCanvas(one, 'link', [], link);
  const movedToFreeB = editCanvas(one, 'move-link', [], {
    oldTo: 'n3', oldPort: 0, from: 'src', to: 'n2', port: 1,
  });
  assert.equal(input(movedToFreeB, 'n2', 0).from, 'n1');
  assert.equal(input(movedToFreeB, 'n2', 1).from, 'src');
});

test('move-link rejects feedback cycles and cross-domain endpoints without mutating the graph', () => {
  const graph = chain(['gain', 'highpass']);
  const before = structuredClone(graph);
  assert.throws(() => editCanvas(graph, 'move-link', [], {
    oldTo: 'n1', oldPort: 0, from: 'n2', to: 'n1', port: 0,
  }), /Cycle/);
  assert.deepEqual(graph, before);

  const noted = add(graph, 'note', { draft: true });
  const notedBefore = structuredClone(noted);
  assert.throws(() => editCanvas(noted, 'move-link', [], {
    oldTo: 'n1', oldPort: 0, from: 'n3', to: 'n1', port: 0,
  }));
  assert.throws(() => editCanvas(noted, 'move-link', [], {
    oldTo: 'n2', oldPort: 0, from: 'n1', to: 'n3', port: 0,
  }));
  assert.throws(() => editCanvas(graph, 'move-link', [], {
    oldTo: 'n2', oldPort: 0, from: 'n1', to: 'missing', port: 0,
  }));
  assert.throws(() => editCanvas(graph, 'move-link', [], {
    oldTo: 'missing', oldPort: 0, from: 'src', to: 'out', port: 0,
  }));
  assert.deepEqual(noted, notedBefore);
  assert.deepEqual(graph, before);

  const recorded = withRecorder(graph);
  const recordedBefore = structuredClone(recorded);
  assert.throws(() => editCanvas(recorded, 'move-link', [], {
    oldTo: 'rec', oldPort: 0, from: 'n1', to: 'rec', port: 0,
  }));
  assert.deepEqual(recorded, recordedBefore);
});

test('enable, bypass, mute and unmute set explicit target states across a mixed batch', () => {
  const graph = chain(['gain', 'highpass', 'lowpass']);
  const ids = ['n1', 'n2', 'n3'];
  const mixed = editCanvas(editCanvas(editCanvas(graph, 'bypass', ['n1']), 'mute', ['n2']), 'unmute', ['n3']);
  assert.equal(node(mixed, 'n1').bypass, true);
  assert.equal(node(mixed, 'n2').muted, true);
  assert.equal(node(mixed, 'n3').muted, false);

  const bypassed = editCanvas(mixed, 'bypass', ids);
  for (const id of ids) assert.equal(node(bypassed, id).bypass, true);
  assert.equal(node(bypassed, 'n2').muted, true);
  const enabled = editCanvas(bypassed, 'enable', ids);
  for (const id of ids) assert.equal(node(enabled, id).bypass, false);
  const muted = editCanvas(enabled, 'mute', ids);
  for (const id of ids) assert.equal(node(muted, id).muted, true);
  const unmuted = editCanvas(muted, 'unmute', ids);
  for (const id of ids) assert.equal(node(unmuted, id).muted, false);
  assert.deepEqual(graph, chain(['gain', 'highpass', 'lowpass']));
});

test('canvas model toggle commands still flip batch state through explicit targets', () => {
  const graph = chain(['gain', 'highpass']);
  const mix = studioMix();
  mix.racks = { 'bus.A1': graph };
  const model = { mix, positions: {}, live: false, inUse: false, strips: { showGraph: () => true } };
  let applied = 0;
  const edits = canvasModel({
    model, apply: fn => { fn(); applied++; }, recorder: { allowed: () => true }, openCard: () => false,
  });
  const keys = ['bus.A1/n1', 'bus.A1/n2'];
  assert.deepEqual(edits.change('toggle-bypass', keys), []);
  assert.equal(node(mix.racks['bus.A1'], 'n1').bypass, true);
  assert.equal(node(mix.racks['bus.A1'], 'n2').bypass, true);
  assert.deepEqual(edits.change('toggle-bypass', keys), []);
  assert.equal(node(mix.racks['bus.A1'], 'n1').bypass, false);
  assert.equal(node(mix.racks['bus.A1'], 'n2').bypass, false);
  assert.deepEqual(edits.change('toggle-mute', keys), []);
  assert.equal(node(mix.racks['bus.A1'], 'n1').muted, true);
  assert.equal(node(mix.racks['bus.A1'], 'n2').muted, true);
  assert.deepEqual(edits.change('toggle-mute', keys), []);
  assert.equal(node(mix.racks['bus.A1'], 'n1').muted, false);
  assert.equal(node(mix.racks['bus.A1'], 'n2').muted, false);
  assert.ok(applied >= 4);
});

test('a bulk rewire must match the entire preview and remain acyclic',()=>{
  const graph=add(add(chain(['gain','gate']),'gain',{branchFrom:'n1'}),'gain',{draft:true});
  const targets=graph.links.filter(link=>link.from==='n1');
  const args={from:'n1',replacement:'n4',targets};
  const next=editCanvas(graph,'fan',[],args);
  assert.equal(next.links.filter(l=>l.from==='n4').length,2);
  assert.equal(input(next,'out').from,'n2');
  assert.throws(()=>editCanvas(graph,'fan',[],{...args,targets:targets.slice(1)}));
  assert.throws(()=>editCanvas(graph,'fan',[],{...args,replacement:'n2'}));
  assert.equal(editCanvas(graph,'fan',[],{...args,replacement:null}).links.length,graph.links.length-2);
  assert.deepEqual(graph.links.filter(link=>link.from==='n1'),targets);
  const join=chain(['gain','mix']);
  const deleted=editCanvas(join,'delete',['n2']);
  assert.equal(input(deleted,'out'),undefined);
});

test('a repeated preset renews instance IDs and invalidates a pending upstream paste',()=>{
  const model={mix:studioMix(),positions:new Map()};
  const scope='bus.A1', key=scope+'/n1';
  model.mix.racks={[scope]:makePreset('podcast')};
  const edits=canvasModel({model,apply:fn=>fn(),recorder:{allowed:()=>true}});
  const previous=canvasId(node(model.mix.racks[scope],'n1'));
  assert.ok(edits.change('copy',[key]));
  assert.equal(edits.upstream(scope).length,1);
  assert.ok(edits.change('preset',[scope],{id:'podcast'}));
  assert.notEqual(canvasId(node(model.mix.racks[scope],'n1')),previous);
  assert.equal(edits.upstream(scope).length,0);
  assert.equal(edits.change('paste-inputs',[scope]),false);
  assert.equal(edits.change('paste',[scope]).length,1);
  assert.ok(edits.change('copy',[key]));
  model.positions=new Map();
  assert.equal(edits.change('paste-inputs',[scope]),false);
});
