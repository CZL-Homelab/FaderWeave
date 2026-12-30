// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { editCanvas } from '../apps/studio/canvas-edit.mjs';
import { compileGraph, emptyGraph, processorId, validateGraph } from '../packages/routes/workflow.mjs';

const add = (g, kind, args = {}) => editCanvas(g, 'add', [], { kind, ...args });
const node = (g, id) => g.nodes.find(n => n.id === id);
const from = (g, to, port = 0) => g.links.find(l => l.to === to && l.port === port)?.from;
const outputsOf = (g, id) => g.links.filter(l => l.from === id).length;
const silence = [['silence', 0, 0]];

test('batch toggle applies one uniform target state; a held snapshot restores mixed states / 批量切换按统一目标态，快照恢复混合状态', () => {
  const g = add(add(emptyGraph(), 'gain'), 'delay'); // src -> n1 gain -> n2 delay -> out
  const before = structuredClone(g);
  const mixed = editCanvas(editCanvas(g, 'mute', ['n1']), 'bypass', ['n2']);
  assert.equal(node(mixed, 'n1').muted, true);
  assert.equal(node(mixed, 'n2').bypass, true);
  assert.deepEqual(g, before, 'edits never mutate the input graph');

  // Uniform target, not a per-node flip: both members end muted, other flags kept.
  const both = editCanvas(mixed, 'mute', ['n1', 'n2']);
  assert.equal(node(both, 'n1').muted, true);
  assert.equal(node(both, 'n2').muted, true);
  assert.equal(node(both, 'n2').bypass, true);
  // Single-member selection leaves the rest untouched.
  const one = editCanvas(both, 'unmute', ['n2']);
  assert.equal(node(one, 'n2').muted, false);
  assert.equal(node(one, 'n1').muted, true);
  // A mute/unmute round trip does not resurrect the previous mixed state.
  const roundTrip = editCanvas(editCanvas(both, 'unmute', ['n1', 'n2']), 'mute', ['n1', 'n2']);
  assert.notDeepEqual(roundTrip, mixed);
  // Restoring the held snapshot is the only way back to the mixed state.
  assert.deepEqual(mixed, editCanvas(editCanvas(g, 'mute', ['n1']), 'bypass', ['n2']));

  // enable clears bypass uniformly; the restored chain compiles normally.
  const enabled = editCanvas(editCanvas(one, 'enable', ['n1', 'n2']), 'unmute', ['n1', 'n2']);
  assert.equal(node(enabled, 'n2').bypass, false);
  assert.deepEqual(compileGraph(enabled), [['gain', 0, 0, 0], ['delay', 1, 0, 260, 28, 22]]);
  assert.deepEqual(g, before);
});

test('paste keeps internal edges, drops external ones and never reuses instances / 粘贴保留内部边、丢弃外部边且不复用实例', () => {
  const source = add(add(emptyGraph(), 'gain'), 'delay');
  const original = structuredClone(source);
  const result = editCanvas(emptyGraph(), 'paste', [], { source, ids: ['n1', 'n2'] });

  // Internal edge n1 -> n2 survives even though the pasted ids collide.
  assert.equal(from(result, 'n2'), 'n1');
  // External edges (src -> n1 and n2 -> out) are discarded; the copy is an island.
  assert.equal(from(result, 'n1'), undefined);
  assert.equal(outputsOf(result, 'n2'), 0);
  // The target's own src -> out dry path survives: paste replaces no part of it.
  assert.deepEqual(compileGraph(result), []);
  // A colliding id still yields a brand-new processor instance.
  assert.notEqual(processorId(node(result, 'n1')), processorId(node(source, 'n1')));
  assert.deepEqual(source, original, 'paste never mutates the clipboard source');

  // Pasting again creates further fresh instances, not reused ones.
  const twice = editCanvas(result, 'paste', [], { source, ids: ['n1', 'n2'] });
  assert.equal(twice.nodes.length, 6);
  assert.equal(new Set(twice.nodes.map(n => n.id)).size, twice.nodes.length);
  assert.equal(from(twice, 'n4'), 'n3');
  assert.notEqual(processorId(node(twice, 'n3')), processorId(node(result, 'n1')));

  // Attaching with `after` splices the internal run into the target chain.
  const target = add(emptyGraph(), 'pan');
  const attached = editCanvas(target, 'paste', [], { source, ids: ['n1', 'n2'], after: 'n1' });
  assert.deepEqual(compileGraph(attached), [['pan', 0, 0, 0], ['gain', 1, 0, 0], ['delay', 2, 0, 260, 28, 22]]);
  assert.equal(from(attached, 'out'), 'n3');
});

test('delete bridges only a certain one-in/one-out run; forks and mixes stay open / 删除只桥接确定的一入一出链，分叉与混合节点保持断开', () => {
  // src -> n1 gain forks to n2 highpass and n3 lowpass, which merge at mix n4 -> out.
  const g = {
    nodes: [
      { id: 'src', kind: 'source', x: 40, y: 160 },
      { id: 'out', kind: 'output', x: 880, y: 160 },
      { id: 'n1', kind: 'gain', x: 300, y: 160, values: [0], bypass: false },
      { id: 'n2', kind: 'highpass', x: 520, y: 80, values: [80], bypass: false },
      { id: 'n3', kind: 'lowpass', x: 520, y: 240, values: [10500], bypass: false },
      { id: 'n4', kind: 'mix', x: 700, y: 160, values: [-6, -6], bypass: false },
    ],
    links: [
      { from: 'src', to: 'n1', port: 0 },
      { from: 'n1', to: 'n2', port: 0 },
      { from: 'n1', to: 'n3', port: 0 },
      { from: 'n2', to: 'n4', port: 0 },
      { from: 'n3', to: 'n4', port: 1 },
      { from: 'n4', to: 'out', port: 0 },
    ],
    bypass: false,
  };
  validateGraph(g);
  const before = structuredClone(g);

  // Fork with two outputs: deleting it must not bridge src into either branch.
  const forked = editCanvas(g, 'delete', ['n1']);
  assert.equal(from(forked, 'n2'), undefined);
  assert.equal(from(forked, 'n3'), undefined);
  assert.deepEqual(compileGraph(forked), silence);
  assert.ok(forked.nodes.some(n => n.id === 'n2') && forked.nodes.some(n => n.id === 'n3'));

  // Two-input mix: deleting it leaves the output unconnected, not bridged from a branch.
  const merged = editCanvas(g, 'delete', ['n4']);
  assert.equal(from(merged, 'out'), undefined);
  assert.deepEqual(compileGraph(merged), silence);
  assert.equal(outputsOf(merged, 'n2'), 0);

  // A certain single-in/single-out member still bridges its neighbours.
  const single = editCanvas(g, 'delete', ['n2']);
  assert.equal(from(single, 'n4', 0), 'n1');
  assert.equal(from(single, 'out'), 'n4');
  assert.deepEqual(g, before, 'delete never mutates the input graph');
});

test('duplicate ids are rejected atomically and pasted ids stay unique / 重复ID被原子拒绝，粘贴后ID保持唯一', () => {
  const g = add(emptyGraph(), 'gain');
  const before = structuredClone(g);
  const note = add(g, 'note');
  const noteBefore = structuredClone(note);
  const noteId = node(note, 'n2').id;

  // selection() rejects repeated, unknown and oversized id lists before any change.
  for (const ids of [['n1', 'n1'], ['n1', 'missing'], [], ['src', 'src']]) {
    assert.throws(() => editCanvas(g, 'mute', ids), /Invalid canvas edit/);
    assert.throws(() => editCanvas(g, 'delete', ids), /Invalid canvas edit/);
  }
  assert.throws(() => editCanvas(note, 'paste', [], { source: note, ids: ['n2', 'n2'] }), /Invalid canvas edit/);
  // Notes join selection only for delete, never for mute/bypass.
  assert.throws(() => editCanvas(note, 'mute', [noteId]), /Invalid canvas edit/);
  assert.throws(() => editCanvas(note, 'bypass', [noteId]), /Invalid canvas edit/);
  assert.deepEqual(g, before);
  assert.deepEqual(note, noteBefore);

  // A graph carrying duplicate node ids fails validation before the command runs.
  const dup = structuredClone(g);
  dup.nodes.push({ ...dup.nodes[1], x: dup.nodes[1].x + 100 });
  assert.throws(() => editCanvas(dup, 'mute', ['n1']), /Invalid effect graph/);

  // Pasting onto a target whose ids collide still produces unique fresh ids.
  const source = add(add(emptyGraph(), 'gain'), 'delay');
  const sourceBefore = structuredClone(source);
  const target = structuredClone(source);
  const pasted = editCanvas(target, 'paste', [], { source, ids: ['n1', 'n2'] });
  assert.equal(new Set(pasted.nodes.map(n => n.id)).size, pasted.nodes.length);
  assert.equal(from(pasted, 'n4'), 'n3');
  assert.notEqual(processorId(node(pasted, 'n3')), processorId(node(source, 'n1')));
  assert.deepEqual(source, sourceBefore);
});
