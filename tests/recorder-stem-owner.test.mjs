// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic owner-boundary checks for the read-only stem diagnostic on the
// real recorderTransport. No browser, device or host post is involved:
// a minimal DOM stub only satisfies banner construction/painting, and the
// stemSnapshot closure plays mountStudio's private revision/queued owner.
import test from 'node:test';
import assert from 'node:assert/strict';
import { studioMix } from '../packages/routes/studio.mjs';
import { assignRacks, emptyGraph, withRecorder } from '../packages/routes/workflow.mjs';
import { recorderTransport } from '../apps/studio/recorder.mjs';

const child = () => ({ textContent: '', hidden: false, title: '', dataset: {}, onclick: null });
function stubElement() {
  const el = { className: '', hidden: true, innerHTML: '', dataset: {},
    children: [child(), child(), child(), child()] };
  Object.defineProperty(el, 'lastChild', { get: () => el.children.at(-1) });
  return el;
}
globalThis.document = {
  createElement: () => stubElement(),
  querySelector: selector => selector === '#alerts' ? { before() {} } : null
};

const target = letter => 'o:' + letter.repeat(64);

function makeTransport({ withSnapshot = true } = {}) {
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
  const model = { mix, lang: 'en', inUse: true, live: false, switching: '', unavailable: new Set() };
  const state = { phase: 'running', run: 4 };
  const sent = [];
  let stemSnapshot = () => ({ revision: 2, queued: false });
  const options = { model, state, post: msg => sent.push(msg), changed() {} };
  if (withSnapshot) options.stemSnapshot = () => stemSnapshot();
  return {
    transport: recorderTransport(options),
    model, state, mix, sent,
    setSnapshot(fn) { stemSnapshot = fn; },
    selection: [
      { role: 'Programme', busId: 'bus.A1' },
      { role: 'Host', busId: 'bus.A2' }
    ]
  };
}

test('owner diagnostic reviews and rechecks a legal selection without posting', () => {
  const { transport, sent, selection } = makeTransport();
  const before = structuredClone(selection);
  const review = transport.reviewStemSelection(selection);
  assert.deepEqual(review, {
    run: 4, revision: 2,
    tracks: [
      { role: 'Programme', busId: 'bus.A1' },
      { role: 'Host', busId: 'bus.A2' }
    ]
  });
  assert.ok(Object.isFrozen(review) && Object.isFrozen(review.tracks));
  assert.deepEqual(transport.recheckStemSelection(review, selection), review);
  assert.deepEqual(selection, before);
  assert.equal(sent.length, 0, 'diagnostic must not flush or post a mix plan');
});

test('a legal muted selection is still accepted through the owner', () => {
  const { transport, mix, selection } = makeTransport();
  for (const item of [...mix.inputs, ...mix.buses]) { item.mute = true; item.gain = -60; }
  for (const edge of mix.edges) { edge.enabled = false; edge.gain = -60; }
  const review = transport.reviewStemSelection(selection);
  assert.ok(review);
  assert.deepEqual(transport.recheckStemSelection(review, selection), review);
});

test('same-run target swap and revision bump reject the old review, fresh review passes', () => {
  const { transport, mix, setSnapshot, selection } = makeTransport();
  const issued = transport.reviewStemSelection(selection);
  assert.ok(issued);
  mix.buses[0].target = target('e'); // same run, same revision
  assert.equal(transport.recheckStemSelection(issued, selection), null);
  const refreshed = transport.reviewStemSelection(selection);
  assert.ok(refreshed);
  assert.deepEqual(transport.recheckStemSelection(refreshed, selection), refreshed);
  assert.equal(transport.recheckStemSelection(issued, selection), null);

  const bumped = makeTransport();
  const old = bumped.transport.reviewStemSelection(bumped.selection);
  bumped.setSnapshot(() => ({ revision: 3, queued: false }));
  assert.equal(bumped.transport.recheckStemSelection(old, bumped.selection), null);
  assert.equal(bumped.transport.reviewStemSelection(bumped.selection).revision, 3);
});

test('pending queued plan, busy take and stopped or non-local state fail closed', () => {
  const pending = makeTransport();
  pending.setSnapshot(() => ({ revision: 2, queued: 7 }));
  assert.equal(pending.transport.reviewStemSelection(pending.selection), null);
  pending.setSnapshot(() => ({ revision: 2, queued: true }));
  assert.equal(pending.transport.reviewStemSelection(pending.selection), null);
  assert.equal(pending.sent.length, 0);

  const busy = makeTransport();
  const issued = busy.transport.reviewStemSelection(busy.selection);
  busy.transport.start('bus.A1');
  assert.equal(busy.sent.length, 1, 'only the explicit single-bus start posts');
  assert.equal(busy.transport.busy(), true);
  assert.equal(busy.transport.reviewStemSelection(busy.selection), null);
  assert.equal(busy.transport.recheckStemSelection(issued, busy.selection), null);
  assert.equal(busy.sent.length, 1, 'diagnostic while busy must not post');

  for (const mutate of [
    t => { t.state.phase = 'idle'; },
    t => { t.model.inUse = false; },
    t => { t.model.live = {}; },
    t => { t.model.live = 'phone'; },
    t => { t.model.switching = 'in1'; },
    t => { t.model.unavailable = new Set(['bus.A1']); },
    t => { delete t.model.switching; },
    t => { delete t.model.unavailable; }
  ]) {
    const fixture = makeTransport();
    mutate(fixture);
    assert.equal(fixture.transport.reviewStemSelection(fixture.selection), null);
  }
});

test('missing or unknown owner snapshot is rejected, not guessed', () => {
  const bare = makeTransport({ withSnapshot: false });
  assert.equal(bare.transport.reviewStemSelection(bare.selection), null);

  for (const bad of [
    () => ({ revision: 2 }),                       // queued unknown
    () => ({ revision: 2, queued: false, extra: 1 }),
    () => null,
    () => { throw Error('owner unavailable'); }
  ]) {
    const fixture = makeTransport();
    fixture.setSnapshot(bad);
    assert.equal(fixture.transport.reviewStemSelection(fixture.selection), null);
    assert.equal(fixture.sent.length, 0);
  }
});

test('existing single-bus start/stop/summary behaviour is unchanged', () => {
  const { transport, sent } = makeTransport();
  assert.equal(transport.busy(), false);
  assert.equal(transport.summary(4), null);
  transport.start('bus.A1');
  assert.deepEqual(sent, [{ action: 'record', op: 'start', run: 4, slot: 0 }]);
  transport.receive({ run: 4, slot: 0, phase: 'recording', frames: 48000 });
  assert.equal(transport.busy(), true);
  assert.deepEqual(transport.summary(4), { bus: 'A1', phase: 'recording', time: '00:00:01' });
  transport.stop('bus.A1');
  assert.deepEqual(sent.at(-1), { action: 'record', op: 'stop', run: 4, slot: 0 });
  assert.equal(transport.summary(4).phase, 'finishing');
});
