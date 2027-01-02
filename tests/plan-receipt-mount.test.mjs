// SPDX-License-Identifier: AGPL-3.0-only
// Real mountStudio composition of the plan-receipt diagnostic. Kept in
// its own file so host.mjs is first evaluated with the WebView stub in
// place (other tests import packages/routes/studio.mjs, which pulls
// host.mjs in, and a cached `host` cannot be re-pointed). Synthetic
// only: DOM stub and in-memory host messages, no device or recording.
import test from 'node:test';
import assert from 'node:assert/strict';
// Real mountStudio composition: the diagnostic reads mountStudio's
// private revision/queued and live state, posts only on an explicit
// query, and withdraws on stop.
test('mountStudio plan-receipt diagnostic uses the live revision and withdraws on stop', async t => {
  const { createDom } = await import('./canvas-dom-shim.mjs');
  const { translator } = await import('../apps/console/i18n.mjs');
  const dom = createDom();
  const { doc, win, body } = dom;
  Object.assign(globalThis, { innerWidth: 1200, innerHeight: 800 });
  let receive;
  t.after(() => { dom.uninstall(); delete globalThis.innerWidth; delete globalThis.innerHeight; });
  const sent = [];
  let throwPlanReceipt = false;
  const alerts = doc.createElement('div');
  alerts.id = 'alerts';
  body.append(alerts);
  win.chrome = { webview: {
    addEventListener(type, handler) { if (type === 'message') receive = data => handler({ data }); },
    postMessage(data) {
      if (typeof data !== 'string' && data.action === 'planReceipt' && throwPlanReceipt) throw Error('host gone');
      if (typeof data !== 'string') sent.push(data);
    }
  } };
  const { mountStudio, canvasHistory, mixSnapshot } = await import('../apps/studio/studio.mjs');
  const { identityFixture } = await import('./desktop/mute_identity_checks.mjs');
  const { devices, scene } = identityFixture();
  localStorage.setItem('fw.studio.scenes.v1', JSON.stringify([scene]));
  const model = { lang: 'en', positions: new Map(), past: [], future: [] };
  const history = canvasHistory();
  let studio;
  const apply = (change, defer, graph) => {
    const before = mixSnapshot(model.mix);
    change();
    if (graph) history.mark(before, model.mix);
    model.past.push(before);
    studio.commit();
  };
  studio = mountStudio({ model, render() {}, receive() {}, changeContext(mix, selected) {
    Object.assign(model, { mix, selected });
  }, apply });
  model.t = translator('en', studio.messages);
  const panel = doc.querySelector('#studio-panel');
  panel.showModal = () => { panel.open = true; };
  panel.close = () => { panel.open = false; };
  const last = action => sent.findLast(message => message.action === action);
  studio.action('load-scene', null, { dataset: { index: '0' } });
  receive({ type: 'catalog', devices });
  studio.action('run-audio');
  receive({ type: 'catalog', devices });
  studio.action('confirm-start');
  const { run } = last('start');
  receive({ type: 'engine', run, state: 'running', buffer: 480 });
  assert.equal(studio.planReceiptDiagnostic.query(), null, 'no mix posted yet: revision 0 must not query');
  assert.equal(last('planReceipt'), undefined);
  apply(() => { model.mix.edges[0].enabled = !model.mix.edges[0].enabled; });
  assert.equal(last('mix').revision, 1);
  assert.deepEqual(studio.planReceiptDiagnostic.query(), { query: 1, run, revision: 1, binding: 0 });
  assert.deepEqual(last('planReceipt'), { action: 'planReceipt', run, revision: 1, query: 1 });
  receive({ type: 'planReceipt', run, revision: 1, query: 99, state: 'applied' });
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'stale query echo must not confirm');
  receive({ type: 'planReceipt', run, revision: 1, query: 1, state: 'applied' });
  assert.deepEqual(studio.planReceiptDiagnostic.latest(), {
    run, revision: 1, binding: 0, state: 'applied', confirmed: true, query: 1
  });
  // Queued plan: scheduling a frame withdraws the confirmed receipt
  // immediately and irreversibly; committing the new revision does
  // not revive it. Only a fresh response for the new revision does.
  model.mix.edges[1].enabled = !model.mix.edges[1].enabled;
  studio.update();
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'queued plan withdraws the confirmed receipt');
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'repeated reads stay withdrawn');
  assert.equal(studio.planReceiptDiagnostic.query(), null, 'queued plan gates a new query');
  assert.equal(last('planReceipt').query, 1, 'gated query posts nothing');
  dom.pumpFrames();
  assert.equal(last('mix').revision, 2);
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'new revision does not revive the old receipt');
  assert.deepEqual(studio.planReceiptDiagnostic.query(), { query: 2, run, revision: 2, binding: 0 });
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'waiting shows no old applied');
  receive({ type: 'planReceipt', run, revision: 2, query: 1, state: 'applied' });
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'stale query echo cannot pollute the new query');
  receive({ type: 'planReceipt', run, revision: 2, query: 2, state: 'applied' });
  assert.deepEqual(studio.planReceiptDiagnostic.latest(), {
    run, revision: 2, binding: 0, state: 'applied', confirmed: true, query: 2
  });
  // A throwing planReceipt post fails closed: prior confirmation is
  // withdrawn and nothing is left outstanding; the next query works.
  throwPlanReceipt = true;
  assert.equal(studio.planReceiptDiagnostic.query(), null);
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'throwing post withdraws the prior confirmation');
  throwPlanReceipt = false;
  assert.deepEqual(studio.planReceiptDiagnostic.query(), { query: 4, run, revision: 2, binding: 0 },
    'the thrown post burned query 3; the sequence never reuses it');
  assert.equal(studio.planReceiptDiagnostic.latest(), null);
  receive({ type: 'planReceipt', run, revision: 2, query: 4, state: 'applied' });
  assert.equal(studio.planReceiptDiagnostic.latest().confirmed, true);
  // Port loss withdraws the receipt; clearing the mask does not revive
  // it. A fresh query and response is required.
  receive({ type: 'portStatus', run, unavailable: 1 });
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'portStatus withdraws the receipt');
  receive({ type: 'portStatus', run, unavailable: 0 });
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'clearing the unavailable mask does not revive it');
  assert.deepEqual(studio.planReceiptDiagnostic.query(), { query: 5, run, revision: 2, binding: 0 });
  receive({ type: 'planReceipt', run, revision: 2, query: 5, state: 'applied' });
  assert.equal(studio.planReceiptDiagnostic.latest().confirmed, true);
  // A hold message applies a non-renderer safe plan natively, so the
  // mount owner withdraws the receipt even though the hold binding
  // itself is not installed in this synthetic run.
  receive({ type: 'hold', run, epoch: 0, slot: 1, closed: true });
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'hold message withdraws the receipt');
  assert.deepEqual(studio.planReceiptDiagnostic.query(), { query: 6, run, revision: 2, binding: 0 });
  receive({ type: 'planReceipt', run, revision: 2, query: 6, state: 'applied' });
  assert.equal(studio.planReceiptDiagnostic.latest().confirmed, true);
  // A hotkey dispatch is likewise a non-renderer safe plan event.
  receive({ type: 'hotkey', run, serial: 1, time: Date.now(), key: 'Ctrl+F2' });
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'hotkey message withdraws the receipt');
  studio.action('stop-engine');
  receive({ type: 'engine', run, state: 'stopped' });
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'stop withdraws the cached receipt');
  assert.equal(studio.planReceiptDiagnostic.query(), null);
  // Restart into a fresh run: revision resets and the query sequence
  // does not. A late response carrying the old run must not confirm
  // the new run's first revision.
  studio.action('probe');
  const nextRun = last('start').run;
  assert.notEqual(nextRun, run);
  receive({ type: 'engine', run: nextRun, state: 'running', buffer: 480 });
  apply(() => { model.mix.edges[0].enabled = !model.mix.edges[0].enabled; });
  assert.equal(last('mix').revision, 1, 'new run revision resets to 1');
  assert.deepEqual(studio.planReceiptDiagnostic.query(), { query: 7, run: nextRun, revision: 1, binding: 0 });
  receive({ type: 'planReceipt', run, revision: 1, query: 7, state: 'applied' });
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'old-run response must not confirm the new run');
  receive({ type: 'planReceipt', run: nextRun, revision: 1, query: 7, state: 'applied' });
  assert.equal(studio.planReceiptDiagnostic.latest().confirmed, true);
});
