// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { sendPreview } from '../apps/studio/send-preview.mjs';
import { plan, studioMix } from '../packages/routes/studio.mjs';
import { visitRoutes } from '../packages/routes/mix.mjs';
const cell = (mix, i, j) => i * mix.buses.length + j;
// Independent reference: edit a clone, then ask plan and visitRoutes.
function reference(mix, inputId, flips, gains) {
  const draft = structuredClone(mix), i = draft.inputs.findIndex(input => input.id === inputId);
  for (const id of flips) {
    const j = draft.buses.findIndex(bus => bus.id === id);
    draft.edges[cell(draft, i, j)].enabled = !draft.edges[cell(draft, i, j)].enabled;
  }
  for (const [id, gain] of gains) {
    const j = draft.buses.findIndex(bus => bus.id === id);
    draft.edges[cell(draft, i, j)].gain = gain;
  }
  const reasons = [];
  visitRoutes(draft, (_e, _i, _b, reason) => reasons.push(reason));
  return { draft, i, sends: plan(draft).sends, reasons };
}
// Compare every cell with plan and assert the caller's graph is unchanged.
function check(mix, inputId, flips = new Set(), gains = new Map()) {
  const flags=Array.from(flips), values=Array.from(gains);
  const snapshot = structuredClone(mix), out = sendPreview(mix, inputId, flips, gains);
  assert.deepEqual(mix, snapshot, 'original mix is unchanged');
  assert.deepEqual([...flips],flags);
  assert.deepEqual([...gains],values);
  assert.ok(out, 'preview is produced');
  const before = reference(snapshot, inputId, new Set(), new Map());
  const after = reference(snapshot, inputId, flips, gains), i = before.i;
  assert.deepEqual(out, { trial: false, rows: snapshot.buses.map((bus, j) => {
    const k = cell(snapshot, i, j);
    return { id: bus.id,
      before: { enabled: snapshot.edges[k].enabled, reason: before.reasons[k], levels: before.sends[k] },
      after: { enabled: after.draft.edges[k].enabled, reason: after.reasons[k], levels: after.sends[k] },
      isolation: 'listenerUnknown' };
  }) });
  return out;
}

test('gain-only uses plan and leaves the mix intact', () => {
  const mix = studioMix(4, 3, true); mix.edges[0].enabled = true; mix.edges[1].enabled = true; mix.edges[2].enabled = false;
  mix.inputs[0].gain = -3; mix.buses[0].gain = -2;
  const out = check(mix, 'in1', new Set(), new Map([['bus.A1', 12], ['bus.A2', -60], ['bus.A3', 12]]));
  assert.equal(out.rows[0].after.reason, 'open');
  assert.notDeepEqual(out.rows[0].after.levels, out.rows[0].before.levels);
  assert.deepEqual([out.rows[1].after.reason, out.rows[1].after.levels], ['sendOff', [0, 0]]);
  assert.deepEqual([out.rows[2].after.reason, out.rows[2].after.levels, out.rows[2].after.enabled],
    ['disconnected', [0, 0], false]);
});

test('flips and gains combine on the same routes', () => {
  const mix = studioMix(4, 3, true);
  mix.edges[0].enabled = true; mix.edges[1].enabled = false; mix.edges[2].enabled = true;
  mix.inputs[0].gain = -6; mix.buses[1].gain = -4;
  const out = check(mix, 'in1', new Set(['bus.A1', 'bus.A2']), new Map([['bus.A1', 4], ['bus.A2', 12]]));
  assert.equal(out.rows[0].after.reason, 'disconnected');
  assert.equal(out.rows[1].after.reason, 'open');
  assert.notDeepEqual(out.rows[1].after.levels, out.rows[1].before.levels);
  assert.deepEqual(out.rows[2].after, out.rows[2].before);
});

test('rejects invalid gains and ids without side effects', () => {
  const mix = studioMix(4, 3, true), snapshot = structuredClone(mix);
  const bad = [
    [new Set(), null], [new Set(), []], [new Set(), { 'bus.A1': 0 }],
    [new Set(), new Map([['bus.A1', NaN]])], [new Set(), new Map([['bus.A1', Infinity]])],
    [new Set(), new Map([['bus.A1', 12.01]])], [new Set(), new Map([['bus.A1', -60.01]])],
    [new Set(), new Map([['bus.A1', null]])], [new Set(), new Map([['bus.A1', '0']])],
    [new Set(), new Map([['bus.A9', 0]])], [new Set(['bus.A9']), new Map()],
    [new Set(['bus.A1']), new Map([['bus.A9', 0]])], [['bus.A1'], new Map()]];
  for (const [flips, gains] of bad) assert.equal(sendPreview(mix, 'in1', flips, gains), null);
  assert.equal(sendPreview(mix, 'in9', new Set(), new Map([['bus.A1', 0]])), null);
  assert.equal(sendPreview({ ...mix, probe: 'yes' }, 'in1', new Set(), new Map([['bus.A1', 0]])), null);
  assert.deepEqual(mix, snapshot);
  assert.equal(sendPreview(studioMix(1,1),'in1',new Set(['bus.A1']),new Map([['bus.A1',12]])).rows[0].after.reason,'unassigned');
});

test('gains and flips cannot bypass input or bus mutes', () => {
  const mix = studioMix(4, 2, true); mix.edges[0].enabled = true; mix.edges[1].enabled = false; mix.edges[2].enabled = true;
  mix.inputs[0].mute = true; mix.buses[0].mute = true;
  const gains = new Map([['bus.A1', 12], ['bus.A2', 12]]);
  const muted = check(mix, 'in1', new Set(['bus.A2']), gains);
  assert.deepEqual(muted.rows.map(row => [row.after.reason, row.after.levels]),
    [['muted', [0, 0]], ['muted', [0, 0]]]);
  const busMuted = check(mix, 'in2', new Set(['bus.A2']), new Map([['bus.A1', 12]]));
  assert.deepEqual([busMuted.rows[0].after.reason, busMuted.rows[0].after.levels], ['busMuted', [0, 0]]);
  assert.deepEqual([mix.inputs[0].mute, mix.buses[0].mute], [true, true]);
});

test('covers every cell of the 8x8 matrix', () => {
  const mix = studioMix(8, 8, true); mix.edges.forEach((edge, k) => { edge.enabled = k % 3 !== 0; });
  mix.inputs[6].gain = -4; mix.buses[7].gain = 3;
  const flips = new Set(mix.buses.filter((_bus, j) => j % 2).map(bus => bus.id));
  const gains = new Map(mix.buses.map((bus, j) => [bus.id, j ? -51 + j * 9 : 12]));
  let cells = 0;
  for (const input of mix.inputs) cells += check(mix, input.id, flips, gains).rows.length;
  assert.equal(cells, 64);
});
