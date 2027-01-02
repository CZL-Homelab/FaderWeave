// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, emptyGraph, withRecorder } from '../packages/routes/workflow.mjs';
import {
  MAX_STEM_SELECTION, STEM_SELECTION_ROLES, reviewStemSelection, stemSelectionReview
} from '../apps/studio/stem-selection-review.mjs';

const target = letter => 'o:' + letter.repeat(64);

function fixture() {
  const mix = studioMix(5, 4);
  mix.buses[0].target = target('a');
  mix.buses[1].target = target('b');
  mix.buses[2].target = target('c');
  mix.buses[3].target = target('d');
  assignRacks(mix, {
    'bus.A1': withRecorder(emptyGraph()),
    'bus.A2': withRecorder(emptyGraph()),
    'bus.A3': withRecorder(emptyGraph()),
    'bus.A4': emptyGraph()
  });
  const runtime = {
    local: true,
    run: 4,
    phase: 'running',
    remote: false,
    live: false,
    switching: '',
    take: null,
    unavailable: new Set()
  };
  const selection = [
    { role: 'Programme', busId: 'bus.A1' },
    { role: 'Host', busId: 'bus.A2' }
  ];
  return { mix, runtime, run: runtime.run, selection };
}

function unchanged(input, check) {
  const before = structuredClone(input);
  const result = check(input);
  assert.deepEqual(input, before);
  return result;
}

test('review accepts explicit two- and three-stem selections without leaking targets or paths', () => {
  assert.deepEqual(STEM_SELECTION_ROLES, ['Programme', 'Host', 'Guest']);
  assert.equal(MAX_STEM_SELECTION, 3);
  assert.equal(stemSelectionReview, reviewStemSelection);

  const two = fixture();
  const first = unchanged(two, reviewStemSelection);
  assert.deepEqual(first, {
    run: 4,
    tracks: [
      { role: 'Programme', busId: 'bus.A1' },
      { role: 'Host', busId: 'bus.A2' }
    ]
  });
  assert.doesNotMatch(JSON.stringify(first), /o:[a-f]{64}|target|path|WAV/i);

  const three = fixture();
  three.selection = [
    { role: 'Guest', busId: 'bus.A3' },
    { role: 'Programme', busId: 'bus.A1' },
    { role: 'Host', busId: 'bus.A2' }
  ];
  assert.deepEqual(unchanged(three, reviewStemSelection), {
    run: 4,
    tracks: [
      { role: 'Guest', busId: 'bus.A3' },
      { role: 'Programme', busId: 'bus.A1' },
      { role: 'Host', busId: 'bus.A2' }
    ]
  });
});

test('duplicate roles, duplicate buses, unknown roles and out-of-range selections fail closed', () => {
  const cases = [
    input => { input.selection = [{ role: 'Programme', busId: 'bus.A1' }, { role: 'Programme', busId: 'bus.A2' }]; },
    input => { input.selection = [{ role: 'Programme', busId: 'bus.A1' }, { role: 'Host', busId: 'bus.A1' }]; },
    input => { input.selection = [{ role: 'Bus', busId: 'bus.A1' }]; },
    input => { input.selection = [{ role: 'programme', busId: 'bus.A1' }]; },
    input => { input.selection = []; },
    input => { input.selection = [
      { role: 'Programme', busId: 'bus.A1' },
      { role: 'Host', busId: 'bus.A2' },
      { role: 'Guest', busId: 'bus.A3' },
      { role: 'Guest', busId: 'bus.A4' }
    ]; },
    input => { input.selection = [{ role: 'Programme', busId: 'bus.A1', target: 'o:' + 'f'.repeat(64) }]; },
    input => { input.selection = [{ role: 'Programme', busId: 'bus.A1', path: 'take.wav' }]; },
    input => { input.selection = null; },
    input => { input.selection = [null]; },
    input => { input.selection = [{ role: 'Programme', busId: 'bus.A9' }]; }
  ];
  for (const mutate of cases) {
    const input = fixture();
    mutate(input);
    assert.equal(unchanged(input, reviewStemSelection), null, String(mutate));
  }
  const overlapping = fixture();
  overlapping.selection = [
    { role: 'Programme', busId: 'bus.A1' },
    { role: 'Host', busId: 'bus.A1' }
  ];
  assert.equal(reviewStemSelection(overlapping), null);
});

test('unallocated buses, missing topologies and missing recorder taps are rejected', () => {
  const unallocated = fixture();
  unallocated.mix.buses[1].target = '';
  unallocated.selection = [{ role: 'Host', busId: 'bus.A2' }];
  assert.equal(unchanged(unallocated, reviewStemSelection), null);

  const noRack = fixture();
  noRack.selection = [{ role: 'Programme', busId: 'bus.A1' }];
  delete noRack.mix.racks['bus.A1'];
  assert.equal(unchanged(noRack, reviewStemSelection), null);

  const noTap = fixture();
  noTap.selection = [{ role: 'Guest', busId: 'bus.A4' }];
  assert.equal(unchanged(noTap, reviewStemSelection), null);

  const brokenTap = fixture();
  brokenTap.mix.racks['bus.A2'].links = brokenTap.mix.racks['bus.A2'].links.filter(link => link.to !== 'rec');
  assert.equal(unchanged(brokenTap, reviewStemSelection), null);

  const duplicateBus = fixture();
  duplicateBus.mix.buses.push({ ...duplicateBus.mix.buses[0] });
  duplicateBus.selection = [{ role: 'Programme', busId: 'bus.A1' }];
  assert.equal(unchanged(duplicateBus, reviewStemSelection), null);
});

test('runtime must be local, matching the current run, running, non-remote, not live, idle and take-free', () => {
  const cases = [
    input => { input.run = 3; },
    input => { input.runtime.run = 5; },
    input => { input.runtime.local = false; },
    input => { input.runtime.local = undefined; },
    input => { input.runtime.phase = 'opening'; },
    input => { input.runtime.phase = 'idle'; },
    input => { input.runtime.remote = true; },
    input => { input.runtime.remote = 'phone'; },
    input => { delete input.runtime.remote; },
    input => { input.runtime.live = true; },
    input => { input.runtime.live = undefined; },
    input => { input.runtime.switching = 'in1'; },
    input => { input.runtime.switching = true; },
    input => { input.runtime.take = { id: 'bus.A1', phase: 'recording' }; },
    input => { input.runtime.take = true; },
    input => { input.runtime.unavailable = new Set(['bus.A2']); },
    input => { input.runtime.unavailable = ['bus.A1']; },
    input => { input.runtime.unavailable = ['bus.A2', 'bus.A3']; },
    input => { input.runtime.unavailable = {}; },
    input => { delete input.runtime; },
    input => { delete input.mix; },
    input => { delete input.mix.racks; },
    input => { input.run = 0; input.runtime.run = 0; }
  ];
  for (const mutate of cases) {
    const input = fixture();
    mutate(input);
    assert.equal(unchanged(input, reviewStemSelection), null, String(mutate));
  }

  const idle = fixture();
  idle.runtime.phase = 'running';
  idle.runtime.switching = false;
  idle.runtime.take = undefined;
  assert.ok(reviewStemSelection(idle));
});
