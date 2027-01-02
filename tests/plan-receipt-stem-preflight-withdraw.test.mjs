// SPDX-License-Identifier: AGPL-3.0-only
// Real mountStudio composition of the stem applied preflight: legal
// Programme/Host recorder graphs, an explicit plan-receipt query and a
// synthetic native `applied` response, then preflight/recheck against
// the exact issued review object. Synthetic DOM/host only; no device,
// file, recording or audio. The snapshot-only review/recheck stays
// untouched by the receipt path.
import test from 'node:test';
import assert from 'node:assert/strict';
import { assignRacks, emptyGraph, withRecorder } from '../packages/routes/workflow.mjs';

const SELECTION = [
  { role: 'Programme', busId: 'bus.A1' },
  { role: 'Host', busId: 'bus.A2' }
];
const hex = letter => 'o:' + letter.repeat(64);

async function mountRunning(t) {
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
  const apply = (change) => {
    const before = mixSnapshot(model.mix);
    change();
    model.past.push(before);
    studio.commit();
  };
  studio = mountStudio({ model, render() {}, receive() {}, changeContext(mix) { Object.assign(model, { mix }); },
    apply(change, defer, graph) { if (graph) history.mark(mixSnapshot(model.mix), model.mix); apply(change); } });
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
  // Legal target graph: both buses already carry o:<64hex> targets
  // from the fixture; give each a recorder tap. Commits revision 1.
  apply(() => assignRacks(model.mix, {
    'bus.A1': withRecorder(emptyGraph()),
    'bus.A2': withRecorder(emptyGraph())
  }));
  assert.equal(last('mix').revision, 1);
  return { dom, studio, sent, receive, last, model, apply, run };
}

const applied = (run, revision, query) => ({ type: 'planReceipt', run, revision, query, state: 'applied' });

test('queued plans, peer target swaps and hold withdraw the preflight', async t => {
  const { dom, studio, model, receive, last, run } = await mountRunning(t);
  const review = studio.stemDiagnostic.review(SELECTION);
  studio.planReceiptDiagnostic.query();
  receive(applied(run, 1, 1));
  const preflight = studio.stemDiagnostic.preflight(review, SELECTION);
  assert.ok(preflight);
  model.mix.buses[1].target = hex('e'); // peer output actually changed, same revision
  assert.equal(studio.stemDiagnostic.recheckApplied(preflight, SELECTION), null);
  model.mix.buses[1].target = hex('5');
  assert.deepEqual(studio.stemDiagnostic.recheckApplied(preflight, SELECTION), preflight,
    'restoring the exact target restores the recheck');
  model.mix.edges[0].enabled = !model.mix.edges[0].enabled;
  studio.update(); // queued, unflushed plan
  assert.equal(studio.stemDiagnostic.recheckApplied(preflight, SELECTION), null);
  assert.equal(studio.stemDiagnostic.preflight(review, SELECTION), null);
  dom.pumpFrames();
  assert.equal(last('mix').revision, 2);
  assert.equal(studio.stemDiagnostic.recheckApplied(preflight, SELECTION), null, 'revision moved on');
  receive({ type: 'hold', run, epoch: 0, slot: 1, closed: true });
  assert.equal(studio.stemDiagnostic.preflight(studio.stemDiagnostic.review(SELECTION), SELECTION), null,
    'hold withdraws the receipt');
});
