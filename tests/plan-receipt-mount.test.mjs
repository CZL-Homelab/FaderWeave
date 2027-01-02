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
  const alerts = doc.createElement('div');
  alerts.id = 'alerts';
  body.append(alerts);
  win.chrome = { webview: {
    addEventListener(type, handler) { if (type === 'message') receive = data => handler({ data }); },
    postMessage(data) { if (typeof data !== 'string') sent.push(data); }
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
  studio.action('stop-engine');
  receive({ type: 'engine', run, state: 'stopped' });
  assert.equal(studio.planReceiptDiagnostic.latest(), null, 'stop withdraws the cached receipt');
  assert.equal(studio.planReceiptDiagnostic.query(), null);
});
