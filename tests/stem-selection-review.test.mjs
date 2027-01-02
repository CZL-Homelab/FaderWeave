// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { inspect } from 'node:util';
import { studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, emptyGraph, withRecorder } from '../packages/routes/workflow.mjs';
import {
  MAX_STEM_SELECTION, STEM_SELECTION_ROLES, diagnosticStemSelectionRecheck,
  recheckStemSelection, reviewStemSelection, stemSelectionRecheck, stemSelectionReview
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
    revision: 2,
    phase: 'running',
    remote: false,
    live: false,
    switching: '',
    take: null,
    queued: null,
    unavailable: new Set()
  };
  const selection = [
    { role: 'Programme', busId: 'bus.A1' },
    { role: 'Host', busId: 'bus.A2' }
  ];
  return { mix, runtime, run: runtime.run, revision: runtime.revision, selection };
}

function unchanged(input, check) {
  const before = structuredClone(input);
  const result = check(input);
  assert.deepEqual(input, before);
  return result;
}

function assertFrozenReview(result, expected) {
  assert.deepEqual(result, expected);
  assert.ok(Object.isFrozen(result));
  assert.ok(Object.isFrozen(result.tracks));
  for (const track of result.tracks) assert.ok(Object.isFrozen(track));
}

test('review accepts explicit two- and three-stem selections without leaking targets or paths', () => {
  assert.deepEqual(STEM_SELECTION_ROLES, ['Programme', 'Host', 'Guest']);
  assert.equal(MAX_STEM_SELECTION, 3);
  assert.equal(stemSelectionReview, reviewStemSelection);
  assert.equal(stemSelectionRecheck, recheckStemSelection);
  assert.equal(diagnosticStemSelectionRecheck, recheckStemSelection);

  const two = fixture();
  const first = unchanged(two, reviewStemSelection);
  assertFrozenReview(first, {
    run: 4,
    revision: 2,
    tracks: [
      { role: 'Programme', busId: 'bus.A1' },
      { role: 'Host', busId: 'bus.A2' }
    ]
  });
  assert.doesNotMatch(JSON.stringify(first), /[ol]:[a-f0-9]{64}|target|path|WAV/i);

  const three = fixture();
  three.selection = [
    { role: 'Guest', busId: 'bus.A3' },
    { role: 'Programme', busId: 'bus.A1' },
    { role: 'Host', busId: 'bus.A2' }
  ];
  assertFrozenReview(unchanged(three, reviewStemSelection), {
    run: 4,
    revision: 2,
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

test('output targets follow Studio validTarget and reject duplicate outputs and loopback feedback', () => {
  for (const value of [
    '', 'l:' + 'a'.repeat(64), 'i:' + 'a'.repeat(64), 'a:500:2000', 'm:player',
    'o:' + 'A'.repeat(64), 'o:' + 'a'.repeat(63), 'o:' + 'a'.repeat(65), 'o:abc',
    'probe', 'null0', ' o:' + 'a'.repeat(64), 'o:' + 'a'.repeat(64) + ' ',
    123, null, {}, ['o:' + 'a'.repeat(64)]
  ]) {
    const input = fixture();
    input.mix.buses[0].target = value;
    input.selection = [{ role: 'Programme', busId: 'bus.A1' }];
    assert.equal(unchanged(input, reviewStemSelection), null, String(value));
  }

  const duplicate = fixture();
  duplicate.mix.buses[1].target = duplicate.mix.buses[0].target;
  assert.equal(unchanged(duplicate, reviewStemSelection), null);

  const existingDuplicate = fixture();
  existingDuplicate.mix.buses[2].target = existingDuplicate.mix.buses[0].target;
  existingDuplicate.selection = [{ role: 'Programme', busId: 'bus.A1' }];
  assert.equal(unchanged(existingDuplicate, reviewStemSelection), null);

  const loopback = fixture();
  loopback.mix.inputs[0].target = 'l:' + 'a'.repeat(64);
  assert.equal(unchanged(loopback, reviewStemSelection), null);

  const unrelatedLoopback = fixture();
  unrelatedLoopback.mix.inputs[0].target = 'l:' + 'f'.repeat(64);
  assertFrozenReview(unchanged(unrelatedLoopback, reviewStemSelection), {
    run: 4,
    revision: 2,
    tracks: [
      { role: 'Programme', busId: 'bus.A1' },
      { role: 'Host', busId: 'bus.A2' }
    ]
  });
});

test('a valid muted selection with closed sends is still accepted without changing routing', () => {
  const input = fixture();
  for (const item of input.mix.inputs) {
    item.mute = true;
    item.gain = -60;
  }
  for (const bus of input.mix.buses) {
    bus.mute = true;
    bus.gain = -60;
  }
  for (const edge of input.mix.edges) {
    edge.enabled = false;
    edge.gain = -60;
  }
  const result = unchanged(input, reviewStemSelection);
  assertFrozenReview(result, {
    run: 4,
    revision: 2,
    tracks: [
      { role: 'Programme', busId: 'bus.A1' },
      { role: 'Host', busId: 'bus.A2' }
    ]
  });
  assert.doesNotMatch(JSON.stringify(result), /[ol]:[a-f0-9]{64}|target|path|WAV/i);
  assertFrozenReview(unchanged(input, current => recheckStemSelection(result, current)), result);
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

test('runtime must be local, matching the current run and revision, running, flushed and idle', () => {
  const cases = [
    input => { input.run = 3; },
    input => { input.runtime.run = 5; },
    input => { delete input.run; },
    input => { delete input.runtime.run; },
    input => { input.revision = 3; },
    input => { input.runtime.revision = 5; },
    input => { delete input.revision; },
    input => { delete input.runtime.revision; },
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
    input => { input.runtime.switching = undefined; },
    input => { input.runtime.switching = 0; },
    input => { input.runtime.switching = {}; },
    input => { delete input.runtime.switching; },
    input => { input.runtime.take = { id: 'bus.A1', phase: 'recording' }; },
    input => { input.runtime.take = true; },
    input => { input.runtime.take = undefined; },
    input => { input.runtime.take = 'bus.A1'; },
    input => { input.runtime.take = 0; },
    input => { delete input.runtime.take; },
    input => { input.runtime.queued = 1; },
    input => { input.runtime.queued = true; },
    input => { input.runtime.queued = 'queued'; },
    input => { input.runtime.queued = 0; },
    input => { input.runtime.queued = undefined; },
    input => { input.runtime.queued = {}; },
    input => { delete input.runtime.queued; },
    input => { input.runtime.unavailable = new Set(['bus.A2']); },
    input => { input.runtime.unavailable = ['bus.A1']; },
    input => { input.runtime.unavailable = ['bus.A2', 'bus.A3']; },
    input => { input.runtime.unavailable = {}; },
    input => { input.runtime.unavailable = new Map(); },
    input => { input.runtime.unavailable = null; },
    input => { input.runtime.unavailable = false; },
    input => { input.runtime.unavailable = ''; },
    input => { input.runtime.unavailable = undefined; },
    input => { input.runtime.unavailable = [null]; },
    input => { input.runtime.unavailable = ['']; },
    input => { delete input.runtime.unavailable; },
    input => { input.mix.inputs = null; },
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

  for (const revision of [0, 1, 2, Number.MAX_SAFE_INTEGER]) {
    const input = fixture();
    input.revision = revision;
    input.runtime.revision = revision;
    assert.ok(reviewStemSelection(input), String(revision));
  }
  for (const revision of [-1, 1.5, NaN, Infinity, -Infinity, Number.MAX_SAFE_INTEGER + 1, '2', null, true, {}, []]) {
    const input = fixture();
    input.revision = revision;
    input.runtime.revision = revision;
    assert.equal(unchanged(input, reviewStemSelection), null, String(revision));
  }

  for (const switching of ['', false, null]) {
    for (const take of ['', false, null]) {
      for (const queued of [false, null]) {
        for (const unavailable of [new Set(), []]) {
          const idle = fixture();
          idle.runtime.switching = switching;
          idle.runtime.take = take;
          idle.runtime.queued = queued;
          idle.runtime.unavailable = unavailable;
          assert.ok(reviewStemSelection(idle),
            `${String(switching)}/${String(take)}/${String(queued)}`);
        }
      }
    }
  }
});

test('recheck matches the current run, revision and ordered selection and returns a frozen review', () => {
  const input = fixture();
  const review = reviewStemSelection(input);
  const rechecked = unchanged(input, current => recheckStemSelection(review, current));
  assertFrozenReview(rechecked, review);
  assert.deepEqual(recheckStemSelection(review, input), review);
  assert.deepEqual(recheckStemSelection({ review, ...input }), review);
  assert.equal(unchanged(input, current => recheckStemSelection({
    run: review.run,
    revision: review.revision,
    tracks: [...review.tracks].reverse()
  }, current)), null);
  assert.equal(recheckStemSelection({ run: review.run, tracks: review.tracks }, input), null);
  assert.equal(recheckStemSelection({ ...review, target: target('e') }, input), null);

  const forged = Object.freeze({
    run: review.run,
    revision: review.revision,
    tracks: Object.freeze(review.tracks.map(track => Object.freeze({ ...track })))
  });
  for (const fake of [
    structuredClone(review),
    { ...review },
    forged,
    { run: review.run, revision: review.revision, tracks: review.tracks }
  ]) {
    assert.equal(unchanged(input, current => recheckStemSelection(fake, current)), null);
  }
});

test('recheck rejects old reviews after a same-run revision bump, output swap or selection change', () => {
  const input = fixture();
  const old = reviewStemSelection(input);

  const bumped = structuredClone(input);
  bumped.revision = 3;
  bumped.runtime.revision = 3;
  assert.equal(unchanged(bumped, current => recheckStemSelection(old, current)), null);
  const newer = reviewStemSelection(bumped);
  assert.equal(newer.revision, 3);
  assert.deepEqual(recheckStemSelection(newer, bumped), newer);

  const outputSwapped = fixture();
  const beforeSwap = reviewStemSelection(outputSwapped);
  outputSwapped.mix.buses[0].target = target('e');
  outputSwapped.revision = 3;
  outputSwapped.runtime.revision = 3;
  assert.equal(unchanged(outputSwapped, current => recheckStemSelection(beforeSwap, current)), null);
  assert.deepEqual(reviewStemSelection(outputSwapped).tracks, [
    { role: 'Programme', busId: 'bus.A1' },
    { role: 'Host', busId: 'bus.A2' }
  ]);

  const selectionChanged = fixture();
  const beforeSelection = reviewStemSelection(selectionChanged);
  selectionChanged.selection = [
    { role: 'Programme', busId: 'bus.A1' },
    { role: 'Guest', busId: 'bus.A3' }
  ];
  assert.equal(unchanged(selectionChanged, current => recheckStemSelection(beforeSelection, current)), null);
});

test('recheck rejects same-run same-revision target replacement and label-preserving swaps', () => {
  const input = fixture();
  const issued = reviewStemSelection(input);
  const replaced = structuredClone(input);
  replaced.mix.buses[0].target = target('e');
  assert.equal(unchanged(replaced, current => recheckStemSelection(issued, current)), null);
  assert.deepEqual(issued.tracks, [
    { role: 'Programme', busId: 'bus.A1' },
    { role: 'Host', busId: 'bus.A2' }
  ]);
  const refreshed = reviewStemSelection(replaced);
  assert.ok(refreshed);
  assert.deepEqual(recheckStemSelection(refreshed, replaced), refreshed);
  assert.equal(recheckStemSelection(issued, replaced), null);

  const swapped = fixture();
  const beforeSwap = reviewStemSelection(swapped);
  const programmeTarget = swapped.mix.buses[0].target;
  swapped.mix.buses[0].target = swapped.mix.buses[1].target;
  swapped.mix.buses[1].target = programmeTarget;
  assert.equal(unchanged(swapped, current => recheckStemSelection(beforeSwap, current)), null);
  const afterSwap = reviewStemSelection(swapped);
  assert.ok(afterSwap);
  assert.deepEqual(recheckStemSelection(afterSwap, swapped), afterSwap);

  const three = fixture();
  three.selection.push({ role: 'Guest', busId: 'bus.A3' });
  const issuedThree = reviewStemSelection(three);
  const guestReplaced = structuredClone(three);
  guestReplaced.mix.buses[2].target = target('e');
  assert.equal(unchanged(guestReplaced, current => recheckStemSelection(issuedThree, current)), null);
  assert.ok(reviewStemSelection(guestReplaced));
});

test('review identity proof stays private in memory and recheck exposes no targets or paths', () => {
  const input = fixture();
  const review = reviewStemSelection(input);
  const rechecked = recheckStemSelection(review, input);
  for (const result of [review, rechecked]) {
    assert.ok(result);
    assert.deepEqual(Object.getOwnPropertyNames(result), ['run', 'revision', 'tracks']);
    assert.equal(Object.getOwnPropertySymbols(result).length, 0);
    assert.equal(Object.getOwnPropertySymbols(result.tracks).length, 0);
    assert.ok(Object.isFrozen(result));
    assert.ok(Object.isFrozen(result.tracks));
    for (const track of result.tracks) {
      assert.deepEqual(Object.getOwnPropertyNames(track), ['role', 'busId']);
      assert.equal(Object.getOwnPropertySymbols(track).length, 0);
      assert.ok(Object.isFrozen(track));
    }
    for (const leaked of [/[ol]:[a-f0-9]{64}/, /target|path|WAV|proof|weakmap/i]) {
      assert.doesNotMatch(JSON.stringify(result), leaked);
      assert.doesNotMatch(inspect(result, { showHidden: true }), leaked);
    }
  }
  assert.deepEqual(rechecked, review);
});

test('recheck fails closed for a pending queued plan or missing state', () => {
  const pending = fixture();
  const issued = reviewStemSelection(pending);
  pending.runtime.queued = 7;
  assert.equal(unchanged(pending, current => recheckStemSelection(issued, current)), null);
  assert.equal(reviewStemSelection(pending), null);

  const missing = fixture();
  const current = reviewStemSelection(missing);
  delete missing.runtime.queued;
  assert.equal(unchanged(missing, input => recheckStemSelection(current, input)), null);

  for (const mutate of [
    input => { delete input.runtime.revision; },
    input => { input.runtime.revision = 3; },
    input => { input.runtime.phase = 'closing'; },
    input => { input.runtime.live = true; },
    input => { input.runtime.unavailable = ['bus.A1']; }
  ]) {
    const input = fixture();
    const review = reviewStemSelection(input);
    mutate(input);
    assert.equal(unchanged(input, value => recheckStemSelection(review, value)), null, String(mutate));
  }
});
