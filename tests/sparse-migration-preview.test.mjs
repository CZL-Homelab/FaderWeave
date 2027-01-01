// SPDX-License-Identifier: AGPL-3.0-only
// Acceptance tests for the read-only sparse migration preview.
// Synthetic scenes only (studioMix), no devices, audio or persistence.
import assert from 'node:assert/strict';
import test from 'node:test';
import { studioMix } from '../packages/routes/studio.mjs';
import { PREVIEW_VERSION, migrationTiers, previewMigration, reverseRoute } from './research/sparse-migration-preview.mjs';

const BUS_ORDER = ['bus.A1', 'bus.A2', 'bus.A3', 'bus.A4', 'bus.A5', 'bus.B1', 'bus.B2', 'bus.B3'];

function deepFreeze(value) {
  if (value && typeof value === 'object') {
    for (const child of Object.values(value)) deepFreeze(child);
    Object.freeze(value);
  }
  return value;
}

function assertRejected(result, code) {
  assert.equal(result.ok, false);
  assert.equal(result.rejected.length, 1);
  assert.equal(result.rejected[0].code, code);
  assert.equal(typeof result.rejected[0].detail, 'string');
  assert.ok(result.rejected[0].detail.length > 0);
  // No partial preview on rejection.
  assert.equal('inputs' in result, false);
  assert.equal('outputs' in result, false);
  assert.equal('routes' in result, false);
  assert.equal('mutes' in result, false);
  assert.equal('preview' in result, false);
  assert.ok(Object.isFrozen(result));
  assert.ok(Object.isFrozen(result.rejected));
  assert.ok(Object.isFrozen(result.rejected[0]));
}

function explicitMapping(mix) {
  const mapping = {};
  mix.inputs.forEach((channel, i) => { mapping[channel.id] = 'c' + (i + 1); });
  mix.buses.forEach((channel, i) => { mapping[channel.id] = 'c' + (mix.inputs.length + i + 1); });
  return mapping;
}

// Derived stable IDs: inputs keep in<N>, buses become out<canonical rank>.
function derivedStable(sourceId) {
  if (sourceId.startsWith('in')) return sourceId;
  const rank = BUS_ORDER.indexOf(sourceId);
  assert.notEqual(rank, -1, 'unexpected bus ' + sourceId);
  return 'out' + (rank + 1);
}

const edgeById = (mix, id) => mix.edges.find(edge => edge.id === id);

test('full 8x8 synthetic scene: 64 routes, mutes, stopped by default, then running', () => {
  const mix = studioMix(8, 8, true);
  mix.inputs[3].mute = true; // in4
  mix.buses[5].mute = true;  // bus.B1 -> out6
  edgeById(mix, 'in1:A1').enabled = true;
  edgeById(mix, 'in1:A1').gain = 12;
  edgeById(mix, 'in2:A1').enabled = true;
  edgeById(mix, 'in2:A1').gain = -60;
  edgeById(mix, 'in3:A1').enabled = false;

  const stopped = previewMigration(mix);
  assert.equal(stopped.ok, true);
  assert.equal(stopped.version, PREVIEW_VERSION);
  assert.equal(stopped.tier, 16);
  assert.deepEqual(stopped.rejected, []);
  assert.equal(stopped.running, false);
  assert.equal(stopped.stopped, true);
  assert.equal(stopped.inputs.length, 8);
  assert.equal(stopped.outputs.length, 8);
  assert.equal(stopped.routes.length, 64);
  assert.deepEqual(stopped.inputs.map(item => item.stableId),
    ['in1', 'in2', 'in3', 'in4', 'in5', 'in6', 'in7', 'in8']);
  assert.deepEqual(stopped.outputs.map(item => item.stableId),
    ['out1', 'out2', 'out3', 'out4', 'out5', 'out6', 'out7', 'out8']);
  assert.deepEqual(stopped.inputs[0], { stableId: 'in1', sourceId: 'in1', title: 'mic', position: 1 });
  assert.deepEqual(stopped.outputs[5], { stableId: 'out6', sourceId: 'bus.B1', title: 'B1', position: 6 });
  assert.equal(stopped.mutes.in4, true);
  assert.equal(stopped.mutes.out6, true);
  assert.equal(stopped.mutes.in1, false);
  assert.equal(Object.keys(stopped.mutes).length, 16);
  assert.ok(stopped.routes.every(route => route.reason === 'stopped'));
  assert.ok(stopped.routes.every(route =>
    typeof route.enabled === 'boolean' && Number.isFinite(route.gain)));

  const running = previewMigration(mix, { running: true });
  assert.equal(running.running, true);
  assert.equal(running.stopped, false);
  const reason = (from, to) => running.routes.find(route => route.from === from && route.to === to).reason;
  assert.equal(reason('in1', 'out1'), 'open');
  assert.equal(reason('in2', 'out1'), 'sendOff');
  assert.equal(reason('in3', 'out1'), 'disconnected');
  assert.equal(reason('in4', 'out1'), 'muted');
  assert.equal(reason('in1', 'out6'), 'busMuted');
  assert.equal(reason('in1', 'out2'), 'open');

  // Deep frozen, and every route reverses to its original edge id.
  assert.ok(Object.isFrozen(running));
  assert.ok(Object.isFrozen(running.inputs) && Object.isFrozen(running.inputs[0]));
  assert.ok(Object.isFrozen(running.outputs) && Object.isFrozen(running.outputs[0]));
  assert.ok(Object.isFrozen(running.routes) && Object.isFrozen(running.routes[0]));
  assert.ok(Object.isFrozen(running.mutes) && Object.isFrozen(running.warnings));
  for (const edge of mix.edges) {
    assert.equal(
      reverseRoute(running, derivedStable(edge.sourceNode), derivedStable(edge.destinationNode)),
      edge.id);
  }
  assert.equal(reverseRoute(running, 'in1', 'nope'), null);
  assert.equal(reverseRoute(null, 'in1', 'out1'), null);
  assert.equal(reverseRoute({ ok: false }, 'in1', 'out1'), null);
});

test('explicit mapping by sourceId gives cN identities and reverses the same edges', () => {
  const mix = studioMix(8, 8, true);
  const preview = previewMigration(mix, { mapping: explicitMapping(mix), running: true });
  assert.equal(preview.ok, true);
  assert.deepEqual(preview.inputs.map(item => item.stableId),
    ['c1', 'c2', 'c3', 'c4', 'c5', 'c6', 'c7', 'c8']);
  assert.deepEqual(preview.outputs.map(item => item.stableId),
    ['c9', 'c10', 'c11', 'c12', 'c13', 'c14', 'c15', 'c16']);
  assert.equal(reverseRoute(preview, 'c1', 'c9'), 'in1:A1');
  assert.equal(reverseRoute(preview, 'c8', 'c16'), 'in8:B3');
  assert.equal(preview.routes[0].fromSourceId, 'in1');
  assert.equal(preview.routes[0].toSourceId, 'bus.A1');
  assert.equal(preview.routes[0].sourceEdgeId, 'in1:A1');
});

test('duplicate stable IDs and duplicate source IDs are rejected, not thrown', () => {
  const mix = studioMix(8, 8, true);
  const mapping = explicitMapping(mix);
  mapping.in2 = mapping.in1; // c1 assigned twice
  assertRejected(previewMigration(mix, { mapping }), 'duplicateStableId');

  const duplicated = studioMix(8, 8, true);
  duplicated.inputs[1].id = 'in1';
  assertRejected(previewMigration(duplicated), 'duplicateSourceId');

  const crossKind = studioMix(8, 8, true);
  crossKind.buses[0].id = 'in1';
  assertRejected(previewMigration(crossKind), 'duplicateSourceId');
});

test('bad and out-of-range edge indices are rejected, unknown channels too', () => {
  for (const [field, value] of [['sourceNode', 'in99'], ['sourceNode', 99],
    ['sourceNode', -1], ['destinationNode', 8], ['destinationNode', 'bus.Z9'],
    ['sourceNode', 'ghost']]) {
    const mix = studioMix(8, 8, true);
    mix.edges[0][field] = value;
    const result = previewMigration(mix);
    if (value === 'ghost' || value === 'bus.Z9') assertRejected(result, 'unknownChannel');
    else assertRejected(result, 'edgeIndexOutOfRange');
  }
  const wrongKind = studioMix(8, 8, true);
  wrongKind.edges[0].sourceNode = 'bus.A1';
  assertRejected(previewMigration(wrongKind), 'unknownChannel');

  // A valid integer index resolves against the array as presented.
  const indexed = studioMix(8, 8, true);
  indexed.edges[0].sourceNode = 0;
  indexed.edges[0].destinationNode = 0;
  const preview = previewMigration(indexed);
  assert.equal(preview.ok, true);
  assert.equal(preview.routes[0].fromSourceId, 'in1');
  assert.equal(preview.routes[0].toSourceId, 'bus.A1');
});

test('edge gains outside the Studio range are rejected; boundaries pass', () => {
  for (const gain of [12.1, -60.1, Number.NaN, Number.POSITIVE_INFINITY, '0']) {
    const mix = studioMix(8, 8, true);
    mix.edges[0].gain = gain;
    assertRejected(previewMigration(mix), 'gainOutOfRange');
  }
  const mix = studioMix(8, 8, true);
  mix.edges[0].gain = 12;
  mix.edges[1].gain = -60;
  assert.equal(previewMigration(mix).ok, true);
});

test('scenes exceeding the chosen tier capacity are rejected', () => {
  const wide = {
    inputs: Array.from({ length: 17 }, (_, i) => ({ id: 'in' + (i + 1), kind: 'input', mute: false })),
    buses: Array.from({ length: 8 }, (_, i) => ({ id: 'bus.A' + (i + 1), kind: 'physicalOutput', mute: false })),
    edges: []
  };
  assertRejected(previewMigration(wide, { tier: 16 }), 'tierCapacity');
  assert.equal(migrationTiers[16].inputs, 16);

  const huge = {
    inputs: Array.from({ length: 129 }, (_, i) => ({ id: 'in' + (i + 1), kind: 'input', mute: false })),
    buses: [{ id: 'bus.A1', kind: 'physicalOutput', mute: false }],
    edges: []
  };
  assertRejected(previewMigration(huge), 'tierCapacity');

  assert.equal(previewMigration(studioMix(8, 8, true), { tier: 32 }).tier, 32);
  assertRejected(previewMigration(studioMix(8, 8, true), { tier: 24 }), 'invalidTier');
});

test('unrepresentable fields appear as warnings naming the dropped field', () => {
  const mix = studioMix(8, 8, true);
  mix.racks = { 'in1:A1': { gain: 0 } };
  mix.layout = 'Potato';
  mix.probeAnnotations = ['synthetic'];
  mix.edges[0].rackClosed = true;

  const preview = previewMigration(mix);
  assert.equal(preview.ok, true);
  assert.equal(preview.routes.length, 64);
  const has = (field, scope) =>
    preview.warnings.some(warning => warning.field === field && warning.scope === scope);
  assert.ok(has('racks', 'scene'));
  assert.ok(has('layout', 'scene'));
  assert.ok(has('probeAnnotations', 'scene'));
  assert.ok(has('probe', 'scene'));
  assert.ok(has('rackClosed', 'edge'));
  assert.ok(has('gain', 'input')); // channel faders are not part of the preview
  assert.ok(preview.warnings.every(warning => warning.code === 'unrepresentableField'));

  // Meaningless values do not warn: a non-probe, layout-less scene stays quiet.
  const plain = previewMigration(studioMix(8, 8, false));
  assert.equal(plain.ok, true);
  assert.equal(plain.warnings.some(warning => warning.field === 'probe'), false);
  assert.equal(plain.warnings.some(warning => warning.field === 'layout'), false);
});

test('display order does not matter: shuffled arrays yield the same preview', () => {
  const mix = studioMix(8, 8, true);
  mix.inputs[2].mute = true;
  mix.buses[1].mute = true;
  edgeById(mix, 'in5:B2').gain = -3;

  const base = previewMigration(mix, { running: true });
  const shuffled = {
    ...mix,
    inputs: [...mix.inputs].reverse(),
    buses: [...mix.buses].reverse(),
    edges: [...mix.edges].reverse()
  };
  assert.deepEqual(previewMigration(shuffled, { running: true }), base);

  const mapping = explicitMapping(mix);
  assert.deepEqual(previewMigration(shuffled, { running: true, mapping }),
    previewMigration(mix, { running: true, mapping }));
});

test('previewing a deep-frozen scene succeeds and the original is unchanged', () => {
  const frozen = deepFreeze(studioMix(8, 8, true));
  const before = JSON.stringify(frozen);
  const preview = previewMigration(frozen, { running: true });
  assert.equal(preview.ok, true);
  assert.equal(preview.routes.length, 64);
  assert.equal(JSON.stringify(frozen), before);
  assert.ok(Object.isFrozen(frozen) && Object.isFrozen(frozen.inputs) &&
    Object.isFrozen(frozen.edges[0]));

  const mix = studioMix(8, 8, true);
  const snapshot = JSON.stringify(mix);
  previewMigration(mix);
  previewMigration(mix, { running: true });
  assert.equal(JSON.stringify(mix), snapshot);
});

test('running reflects only the explicit stop state, default stopped', () => {
  const mix = studioMix(8, 8, true);
  assert.equal(previewMigration(mix).running, false);
  assert.equal(previewMigration(mix, { stopped: true }).running, false);
  assert.equal(previewMigration(mix, { stopped: false }).running, true);
  assert.equal(previewMigration(mix, { running: true }).running, true);
  assertRejected(previewMigration(mix, { running: true, stopped: true }), 'invalidRunning');
  assertRejected(previewMigration(mix, { running: 'yes' }), 'invalidRunning');
});

test('incomplete or foreign mappings are rejected', () => {
  const mix = studioMix(8, 8, true);
  assertRejected(previewMigration(mix, { mapping: { in1: 'c1' } }), 'missingMapping');
  const foreign = explicitMapping(mix);
  foreign.ghost = 'c99';
  assertRejected(previewMigration(mix, { mapping: foreign }), 'unknownChannel');
  assertRejected(previewMigration(mix, { mapping: [] }), 'invalidMapping');
  assertRejected(previewMigration(null), 'invalidScene');
});
