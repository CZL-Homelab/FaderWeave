// SPDX-License-Identifier: AGPL-3.0-only
// Read-only plan-receipt diagnostic: the JS query cache, its recorder
// delegation, and the real mountStudio composition. Synthetic only:
// mock post/current, DOM stubs and in-memory host messages. No device,
// recording, audio or network is involved.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createPlanReceiptQuery, PLAN_RECEIPT_QUERY_MAX } from '../apps/studio/plan-receipt.mjs';

const running = overrides => ({
  inUse: true, phase: 'running', run: 4, revision: 2, binding: 0, queued: false, ...overrides
});
function makeQuery(overrides = {}, options = {}) {
  const sent = [];
  let state = running(overrides);
  const query = createPlanReceiptQuery({
    post: message => sent.push(message),
    current: () => state,
    ...options
  });
  return { query, sent, setState(next) { state = next; } };
}
const reply = (query, overrides = {}) => ({
  type: 'planReceipt', run: 4, revision: 2, query, state: 'applied', ...overrides
});

test('query posts a bounded unique sequence and only a matching applied response confirms', () => {
  const { query, sent } = makeQuery();
  assert.equal(query.latest(), null);
  assert.deepEqual(query.query(), { query: 1, run: 4, revision: 2, binding: 0 });
  assert.deepEqual(sent, [{ action: 'planReceipt', run: 4, revision: 2, query: 1 }]);
  assert.equal(query.receive(reply(1, { state: 'pending' }))?.confirmed, false);
  assert.equal(query.latest().state, 'pending');
  assert.deepEqual(query.query(), { query: 2, run: 4, revision: 2, binding: 0 });
  assert.deepEqual(query.receive(reply(2)), {
    run: 4, revision: 2, binding: 0, state: 'applied', confirmed: true, query: 2
  });
  assert.ok(Object.isFrozen(query.latest()));
});

test('query is gated to the current running run without a queued plan', () => {
  for (const bad of [
    { phase: 'opening' }, { phase: 'idle' }, { phase: 'closing' },
    { inUse: false }, { queued: true }, { revision: 0 }, { run: 0 },
    { binding: -1 }, { binding: 1.5 }, { revision: '2' }
  ]) {
    const fixture = makeQuery(bad);
    assert.equal(fixture.query.query(), null, JSON.stringify(bad));
    assert.equal(fixture.sent.length, 0, 'gated query must not post');
  }
  const throwing = makeQuery();
  // A throwing current() is unknown state, not a reason to guess.
  const guarded = createPlanReceiptQuery({ post() {}, current() { throw Error('owner gone'); } });
  assert.equal(guarded.query(), null);
  assert.equal(throwing.query.query().query, 1, 'gated attempts do not burn sequence numbers');
});

test('old, reordered, duplicate, invalid and unknown responses never confirm', () => {
  const { query } = makeQuery();
  assert.equal(query.receive(reply(1)), null, 'no outstanding query');
  query.query(); // query 1
  query.query(); // query 2 supersedes
  assert.equal(query.receive(reply(1)), null, 'old query is rejected');
  assert.equal(query.pending().query, 2, 'old response leaves the current query outstanding');
  assert.equal(query.receive(reply(2, { state: 'applied', serial: 9 })), null, 'extra field');
  assert.equal(query.receive(reply(2, { state: 'yes' })), null, 'bad state');
  assert.equal(query.receive(reply(2, { run: 5 })), null, 'wrong run');
  assert.equal(query.receive(reply(2, { revision: 3 })), null, 'wrong revision');
  assert.equal(query.receive(reply(2, { binding: 7 })), null, 'wrong binding');
  assert.deepEqual(query.receive(reply(2)), {
    run: 4, revision: 2, binding: 0, state: 'applied', confirmed: true, query: 2
  });
  assert.equal(query.receive(reply(2)), null, 'duplicate delivery is rejected');
  assert.equal(query.latest().confirmed, true, 'duplicate does not change the accepted receipt');
  query.query(); // query 3
  assert.equal(query.receive(reply(3, { state: 'unknown' })), null);
  assert.equal(query.latest(), null, 'matching unknown withdraws a prior confirmation');
});

test('a current revision or binding change between query and response rejects it', () => {
  const bumped = makeQuery();
  bumped.query.query();
  bumped.setState(running({ revision: 3 }));
  assert.equal(bumped.query.receive(reply(1)), null);
  assert.equal(bumped.query.pending(), null);
  assert.equal(bumped.query.latest(), null);

  const rebound = makeQuery();
  rebound.query.query();
  rebound.setState(running({ binding: 12 }));
  assert.equal(rebound.query.receive(reply(1, { binding: 12 })), null);
  assert.equal(rebound.query.latest(), null);

  const queued = makeQuery();
  queued.query.query();
  queued.setState(running({ queued: true }));
  assert.equal(queued.query.receive(reply(1)), null, 'a queued plan means the snapshot moved on');
});

test('sequence exhaustion fails closed and a throwing post leaves nothing outstanding', () => {
  const exhausted = makeQuery({}, { firstQuery: PLAN_RECEIPT_QUERY_MAX });
  assert.equal(exhausted.query.query().query, PLAN_RECEIPT_QUERY_MAX);
  assert.equal(exhausted.query.query(), null);
  assert.equal(exhausted.sent.length, 1, 'exhaustion must not wrap or reuse a query');
  assert.equal(exhausted.query.latest(), null);

  let calls = 0;
  const failing = createPlanReceiptQuery({
    post() { calls++; throw Error('host gone'); },
    current: () => running()
  });
  assert.equal(failing.query(), null);
  assert.equal(failing.pending(), null);
  assert.equal(calls, 1);
});

test('invalidate clears outstanding and cached receipts', () => {
  const { query } = makeQuery();
  query.query();
  query.receive(reply(1));
  assert.equal(query.latest().confirmed, true);
  query.invalidate();
  assert.equal(query.latest(), null);
  assert.equal(query.pending(), null);
});


test('latest and pending re-judge the live owner on every read and never revive', () => {
  const { query, setState } = makeQuery();
  query.query();
  assert.equal(query.receive(reply(1)).confirmed, true);
  // A queued plan withdraws the receipt and the withdrawal is permanent:
  // returning to the same identity must not resurrect it.
  setState(running({ queued: true }));
  assert.equal(query.latest(), null);
  assert.equal(query.latest(), null, 'repeated reads stay withdrawn');
  setState(running());
  assert.equal(query.latest(), null, 'same identity does not revive a withdrawn receipt');
  // A fresh query against the same identity restores only via a response.
  assert.deepEqual(query.query(), { query: 2, run: 4, revision: 2, binding: 0 });
  assert.equal(query.latest(), null, 'waiting for a new response shows no old applied');
  assert.equal(query.receive(reply(2)).confirmed, true);
  // Revision, binding, phase and inUse changes withdraw the same way.
  for (const bad of [{ revision: 3 }, { binding: 9 }, { phase: 'closing' }, { inUse: false }, { run: 5, revision: 1 }]) {
    setState(running(bad));
    assert.equal(query.latest(), null, JSON.stringify(bad));
    setState(running());
    assert.equal(query.latest(), null, 'no revival after ' + JSON.stringify(bad));
  }
  // pending is re-judged too: a queued interval clears the outstanding
  // request irreversibly, even though no response arrived.
  assert.deepEqual(query.query(), { query: 3, run: 4, revision: 2, binding: 0 });
  setState(running({ queued: true }));
  assert.equal(query.pending(), null);
  setState(running());
  assert.equal(query.pending(), null, 'outstanding request does not revive');
  assert.equal(query.receive(reply(3)), null, 'response for a withdrawn query confirms nothing');
  assert.deepEqual(query.query(), { query: 4, run: 4, revision: 2, binding: 0 });
  assert.equal(query.receive(reply(4)).confirmed, true);
});

test('a new run with a reset revision withdraws cached and in-flight receipts', () => {
  const { query, setState } = makeQuery();
  assert.deepEqual(query.query(), { query: 1, run: 4, revision: 2, binding: 0 });
  assert.equal(query.receive(reply(1)).confirmed, true);
  assert.deepEqual(query.query(), { query: 2, run: 4, revision: 2, binding: 0 });
  // Restart: the owner moves to run 5 with revision reset to 1. A
  // response still carrying the old run must withdraw both slots,
  // never confirm the new run by its reused revision.
  setState(running({ run: 5, revision: 1 }));
  assert.equal(query.receive(reply(2)), null);
  assert.equal(query.pending(), null);
  assert.equal(query.latest(), null);
  assert.equal(query.receive(reply(2, { run: 5, revision: 1 })), null,
    'the withdrawn query number stays withdrawn under the new run');
  assert.deepEqual(query.query(), { query: 3, run: 5, revision: 1, binding: 0 });
  assert.equal(query.latest(), null, 'new run waits for its own response');
  assert.equal(query.receive(reply(3, { run: 5, revision: 1 })).confirmed, true);
});

test('switching, unavailable and hold safety coverage gate and withdraw receipts', () => {
  for (const covered of [
    { switching: 'in1' }, { switching: true }, { unavailable: new Set(['in1']) },
    { unavailable: true }, { hold: true }, { hold: 'in1' }
  ]) {
    const fixture = makeQuery();
    fixture.query.query();
    assert.equal(fixture.query.receive(reply(1)).confirmed, true);
    fixture.setState(running(covered));
    assert.equal(fixture.query.latest(), null, 'coverage withdraws: ' + JSON.stringify(Object.keys(covered)));
    assert.equal(fixture.query.query(), null, 'coverage gates new queries');
    fixture.setState(running());
    assert.equal(fixture.query.latest(), null, 'lifting coverage does not revive');
    assert.deepEqual(fixture.query.query(), { query: 2, run: 4, revision: 2, binding: 0 });
    assert.equal(fixture.query.receive(reply(2)).confirmed, true);
  }
  const throwing = createPlanReceiptQuery({
    post() {}, current() { throw Error('owner gone'); }
  });
  assert.equal(throwing.latest(), null);
  assert.equal(throwing.pending(), null);
});

test('array safety coverage uses length and unknown representations fail closed', () => {
  for (const covered of [{ switching: ['in1'] }, { unavailable: ['bus.A1'] }, { hold: ['x'] }]) {
    const fixture = makeQuery();
    fixture.setState(running(covered));
    assert.equal(fixture.query.query(), null, JSON.stringify(covered));
    assert.equal(fixture.sent.length, 0);
  }
  for (const unknown of [{ switching: {} }, { hold: null }, { unavailable: 1.5 }]) {
    // 1.5 is a positive number, already covered; {} and null are unknown.
    const fixture = makeQuery();
    fixture.setState(running(unknown));
    assert.equal(fixture.query.query(), null, JSON.stringify(unknown));
    assert.equal(fixture.sent.length, 0);
  }
  for (const clear of [{ switching: [] }, { unavailable: new Set() }, { hold: 0 }, { switching: '' }]) {
    const fixture = makeQuery();
    fixture.setState(running(clear));
    assert.deepEqual(fixture.query.query(), { query: 1, run: 4, revision: 2, binding: 0 });
  }
});

test('a new query clears the prior confirmation before posting and a throwing post fails closed', () => {
  const { query, setState } = makeQuery();
  query.query();
  assert.equal(query.receive(reply(1)).confirmed, true);
  assert.deepEqual(query.query(), { query: 2, run: 4, revision: 2, binding: 0 });
  assert.equal(query.latest(), null, 'no old applied while the new query waits');
  assert.equal(query.receive(reply(1)), null, 'stale response for the previous query is ignored');
  assert.deepEqual(query.pending(), { query: 2, run: 4, revision: 2, binding: 0 },
    'stale response leaves the new query outstanding');
  assert.equal(query.receive(reply(2)).confirmed, true);

  let fail = false;
  const sent = [];
  const flaky = createPlanReceiptQuery({
    post(message) { if (fail) throw Error('host gone'); sent.push(message); },
    current: () => running()
  });
  flaky.query();
  assert.equal(flaky.receive(reply(1)).confirmed, true);
  fail = true;
  assert.equal(flaky.query(), null);
  assert.equal(flaky.latest(), null, 'throwing post withdraws the prior confirmation');
  assert.equal(flaky.pending(), null);
  fail = false;
  assert.deepEqual(flaky.query(), { query: 3, run: 4, revision: 2, binding: 0 },
    'sequence stays unique after a thrown post');
  assert.equal(flaky.receive(reply(3)).confirmed, true);
});

test('a response matching the outstanding query but not the live owner withdraws both slots', () => {
  const { query, setState } = makeQuery();
  query.query();
  assert.equal(query.receive(reply(1)).confirmed, true);
  query.query(); // query 2, same identity
  setState(running({ revision: 3 }));
  assert.equal(query.receive(reply(2)), null, 'identity moved on between query and response');
  assert.equal(query.pending(), null);
  assert.equal(query.latest(), null);
  setState(running());
  assert.equal(query.latest(), null, 'returning to the issued identity does not revive');
  assert.equal(query.pending(), null);
  assert.deepEqual(query.query(), { query: 3, run: 4, revision: 2, binding: 0 });
  assert.equal(query.receive(reply(3)).confirmed, true);
});

// Recorder delegation: the stem review stays snapshot-only and never
// touches the plan-receipt cache; the three receipt methods delegate
// or fail closed when mountStudio supplied no cache.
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

test('recorder delegates plan-receipt queries without touching the stem review', async () => {
  const { studioMix } = await import('../packages/routes/studio.mjs');
  const { assignRacks, emptyGraph, withRecorder } = await import('../packages/routes/workflow.mjs');
  const { recorderTransport } = await import('../apps/studio/recorder.mjs');
  const mix = studioMix(5, 4);
  mix.buses[0].target = 'o:' + 'a'.repeat(64);
  mix.buses[1].target = 'o:' + 'b'.repeat(64);
  assignRacks(mix, {
    'bus.A1': withRecorder(emptyGraph()), 'bus.A2': withRecorder(emptyGraph()),
    'bus.A3': withRecorder(emptyGraph()), 'bus.A4': emptyGraph()
  });
  const calls = [];
  const cache = {
    query: () => { calls.push('query'); return { query: 9, run: 4, revision: 2, binding: 0 }; },
    receive: data => { calls.push(['receive', data]); return { confirmed: data.state === 'applied' }; },
    latest: () => { calls.push('latest'); return { confirmed: true }; }
  };
  const transport = recorderTransport({
    model: { mix, lang: 'en', inUse: true, live: false, switching: '', unavailable: new Set() },
    state: { phase: 'running', run: 4 },
    post: () => { throw Error('delegation must not post directly'); },
    changed() {},
    stemSnapshot: () => ({ revision: 2, queued: false }),
    planReceipt: cache
  });
  assert.deepEqual(transport.queryPlanReceipt(), { query: 9, run: 4, revision: 2, binding: 0 });
  assert.deepEqual(transport.receivePlanReceipt({ state: 'applied' }), { confirmed: true });
  assert.deepEqual(transport.planReceiptLatest(), { confirmed: true });
  assert.deepEqual(calls.map(call => Array.isArray(call) ? 'receive' : call), ['query', 'receive', 'latest']);
  assert.ok(transport.reviewStemSelection([
    { role: 'Programme', busId: 'bus.A1' }, { role: 'Host', busId: 'bus.A2' }
  ]), 'stem review still works through the snapshot owner');
  assert.equal(calls.length, 3, 'stem review must not call the plan-receipt cache');

  const bare = recorderTransport({
    model: { mix, lang: 'en', inUse: true, live: false, switching: '', unavailable: new Set() },
    state: { phase: 'running', run: 4 }, post() {}, changed() {}
  });
  assert.equal(bare.queryPlanReceipt(), null);
  assert.equal(bare.receivePlanReceipt({}), null);
  assert.equal(bare.planReceiptLatest(), null);
});

test('busy take blocks preflight and binding mismatch is rejected at the owner', async t => {
  const { createDom } = await import('./canvas-dom-shim.mjs');
  const dom = createDom();
  const { doc, body } = dom;
  const alerts = doc.createElement('div');
  alerts.id = 'alerts';
  body.append(alerts);
  const { studioMix } = await import('../packages/routes/studio.mjs');
  const { assignRacks, emptyGraph, withRecorder } = await import('../packages/routes/workflow.mjs');
  const { recorderTransport } = await import('../apps/studio/recorder.mjs');
  const child = () => ({ textContent: '', hidden: false, title: '', dataset: {}, onclick: null });
  const stubElement = () => {
    const el = { className: '', hidden: true, innerHTML: '', dataset: {}, children: [child(), child(), child(), child()] };
    Object.defineProperty(el, 'lastChild', { get: () => el.children.at(-1) });
    return el;
  };
  globalThis.document = { createElement: () => stubElement(), querySelector: () => ({ before() {} }) };
  t.after(() => { dom.uninstall(); delete globalThis.document; });
  const target = letter => 'o:' + letter.repeat(64);
  const mix = studioMix(5, 4);
  mix.buses[0].target = target('a'); mix.buses[1].target = target('b');
  assignRacks(mix, { 'bus.A1': withRecorder(emptyGraph()), 'bus.A2': withRecorder(emptyGraph()) });
  const model = { mix, lang: 'en', inUse: true, live: false, switching: '', unavailable: new Set() };
  const state = { phase: 'running', run: 4 };
  let queries = 0;
  const sent = [];
  const transport = recorderTransport({
    model, state, post: msg => sent.push(msg), changed() {},
    stemSnapshot: () => ({ revision: 2, queued: false, binding: 0 }),
    planReceipt: {
      query() { queries++; return { query: 1, run: 4, revision: 2, binding: 0 }; },
      latest: () => Object.freeze({ run: 4, revision: 2, binding: 0, state: 'applied', confirmed: true, query: 1 })
    }
  });
  const selection = [{ role: 'Programme', busId: 'bus.A1' }, { role: 'Host', busId: 'bus.A2' }];
  const review = transport.reviewStemSelection(selection);
  const preflight = transport.preflightStemApplied(review, selection);
  assert.ok(preflight);
  assert.equal(queries, 0, 'preflight must not call query()');
  transport.start('bus.A1');
  assert.equal(transport.busy(), true);
  assert.equal(transport.preflightStemApplied(review, selection), null, 'busy take blocks preflight');
  assert.equal(transport.recheckStemApplied(preflight, selection), null);
  assert.equal(sent.filter(message => message.action === 'record').length, 1, 'only the explicit start posted');
  const wrongBinding = recorderTransport({
    model, state, post() {}, changed() {},
    stemSnapshot: () => ({ revision: 2, queued: false, binding: 0 }),
    planReceipt: { latest: () => Object.freeze({ run: 4, revision: 2, binding: 9, state: 'applied', confirmed: true, query: 1 }) }
  });
  assert.equal(wrongBinding.preflightStemApplied(wrongBinding.reviewStemSelection(selection), selection), null,
    'receipt for another binding is not current');
});
