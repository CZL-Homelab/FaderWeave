// SPDX-License-Identifier: AGPL-3.0-only
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { demoMix, demoLevels } from '../packages/routes/demo.mjs';
import { faderDb, faderPosition, followSource, graph, trace, warnings } from '../packages/routes/mix.mjs';
import { snapshot } from '../adapters/hydra/protocol.mjs';
import { smartLayout } from '../third_party/audiorouter/layout.mjs';
import { relatedNodeIds } from '../third_party/audiorouter/related.mjs';
import { bezierLength, cometKeyframes } from '../third_party/audiorouter/motion.mjs';
import { wire } from './fixtures.mjs';

test('A call keeps the return and desktop mix out of the chat bus', () => {
  const mix = demoMix();
  const routes = trace(mix).filter(path => path.open);
  assert.deepEqual(routes.map(path => path.id), ['in2:B1', 'in3:A1', 'in5:A1', 'in6:A1']);
  assert.deepEqual(warnings(mix), []);
  mix.edges.find(e => e.id === 'in6:B1').enabled = true;
  assert.deepEqual(warnings(mix), [{ kind: 'echoRisk', id: 'in6' }]);
});

test('The call simulation agrees with the sixteen native strip and bus cases', () => {
  const mix = demoMix('share');
  for (let mask = 0; mask < 16; mask++) {
    const mute = Boolean(mask & 1), solo = Boolean(mask & 2);
    const route = Boolean(mask & 4), busMute = Boolean(mask & 8);
    Object.assign(mix.inputs[0], { mute, solo });
    mix.edges.find(e => e.id === 'in2:B1').enabled = route;
    mix.buses[1].mute = busMute;
    const open = trace(mix).filter(p => p.open && p.bus.code === 'B1').map(p => p.input.role);
    assert.equal(open.includes('mic'), !busMute && route && (solo || !mute), 'Mic ' + mask);
    assert.equal(open.includes('music'), !busMute && !solo, 'Share ' + mask);
    assert.equal(warnings(mix).length, +(mute && solo));
  }
});

test('A muted source still has a strip meter. Other feeds continue', () => {
  const mix = demoMix('share');
  mix.inputs[0].mute = true;
  const levels = demoLevels(mix, 1);
  assert.ok(levels.in2.muted && levels.in2.l > -60);
  assert.ok(levels['bus.B1'].l > -60);
  mix.edges.find(e => e.id === 'in5:B1').gain = -60;
  assert.equal(demoLevels(mix, 1)['bus.B1'].l, -60);
  mix.inputs[0].solo = true;
  assert.ok(demoLevels(mix, 1)['bus.B1'].l > -60);
});

test('A closed input, send or bus marks an enabled path as gated', () => {
  const mix = demoMix();
  const path = () => trace(mix).find(p => p.id === 'in2:B1');
  path().input.gain = -60;
  assert.equal(path().reason, 'faderOff');
  path().input.gain = 0;
  path().bus.gain = -60;
  assert.equal(path().reason, 'busOff');
  mix.edges.find(e => e.id === path().id).gain = -60;
  assert.equal(path().reason, 'sendOff');
  assert.equal(graph(mix).edges.length, 4);
});

test('Fader mapping is reversible in tenths, centred at −15 dB', () => {
  assert.equal(faderDb(0), -60);
  assert.equal(faderDb(0.5), -15);
  assert.equal(faderDb(1), 12);
  for (let value = -600; value <= 120; value++) {
    assert.equal(faderDb(faderPosition(value / 10)), value / 10);
  }
});

test('A unique source follows a rename and slot move, never a replaced or ambiguous device', () => {
  const before = snapshot(wire()).mix;
  const after = structuredClone(before);
  after.inputs[1].name = 'A different name';
  assert.equal(followSource(before, after, 'in2'), 'in2');
  [after.inputs[0].src, after.inputs[1].src] = [after.inputs[1].src, after.inputs[0].src];
  assert.equal(followSource(before, after, 'in2'), 'in5');
  after.inputs[0].src = 'replacement';
  assert.equal(followSource(before, after, 'in2'), null);
  after.inputs[0].src = after.inputs[1].src = before.inputs[1].src;
  assert.equal(followSource(before, after, 'in2'), null);
  assert.equal(followSource(after, before, 'in2'), null);
  assert.equal(followSource(null, after, 'in2'), null);
  assert.equal(followSource(before, after, 'bus.A1'), null);
  const empty = snapshot(wire({ connected: false })).mix;
  assert.equal(followSource(empty, empty, 'in2'), null);
});

test('AudioRouter traversal links both components only when sharing', () => {
  const call = graph(demoMix());
  assert.deepEqual([...relatedNodeIds(call, 'in2')].sort(), ['bus.B1', 'in2']);
  assert.equal(relatedNodeIds(graph(demoMix('share')), 'in2').size, 6);
  assert.equal(relatedNodeIds(call, 'missing').size, 0);
});

test('A dense Hydra matrix keeps 256 sends and has non-overlapping layout', () => {
  const { mix } = snapshot(wire({ full: true }));
  const model = graph(mix);
  assert.equal(model.nodes.length, 32);
  assert.equal(model.edges.length, 256);
  const positions = smartLayout(model);
  assert.deepEqual(positions, smartLayout({ nodes: model.nodes.reverse(), edges: model.edges.reverse() }));
  for (const a of model.nodes) for (const b of model.nodes) {
    if (a.id === b.id) continue;
    const p = positions[a.id], q = positions[b.id];
    assert.ok(Math.abs(p.x - q.x) >= 218 || Math.abs(p.y - q.y) >= 180);
  }
});

test('AudioRouter motion geometry reaches the two actual endpoints', () => {
  const line = 'M 22,44 C 101,44 120,104 202,104';
  const frames = cometKeyframes(line);
  assert.match(frames[0].transform, /22.0px, 44.0px/);
  assert.match(frames.at(-1).transform, /202.0px, 104.0px/);
  assert.ok(bezierLength(line) > Math.hypot(180, 60));
});
