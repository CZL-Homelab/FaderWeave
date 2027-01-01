// SPDX-License-Identifier: AGPL-3.0-only
// Read-only compressor gain reduction cards: field rules, layout codes and
// markup. The live value flow is covered by panel-control.test.mjs; the
// native readings by fw_mixer_tests and fw_bridge_tests.
import test from 'node:test';
import assert from 'node:assert/strict';
import { accepts, decodeCard, encodeCard, fields, liveCard } from '../apps/studio/panel-fields.mjs';
import { quickCards } from '../apps/studio/panel-view.mjs';

const t = (_zh, en) => en;

function view(cards, rows) {
  return { panel: { cards, locked: false, editing: false, index: 0, flow: 'list' }, rows };
}

test('reduction is a live, read-only card for input channels only', () => {
  const spec = fields.reduction;
  assert.equal(spec.code, 'R');
  assert.ok(spec.meter);
  assert.ok(!spec.write, 'the reduction card is always read-only');
  assert.ok(liveCard({ id: 'in1', field: 'reduction' }));
  for (const id of ['in1', 'in5', 'in8']) assert.ok(accepts('reduction', id), id);
  for (const id of ['bus.A1', 'bus.B3', 'in1:A1', 'studio', 'x1a2']) assert.ok(!accepts('reduction', id), id);
});

test('layout codes round-trip the reduction card as read-only', () => {
  const encoded = encodeCard({ ref: 'in1', field: 'reduction', readOnly: true });
  assert.deepEqual(encoded, ['in1', 'R']);
  assert.deepEqual(decodeCard(encoded), ['in1', 'reduction', true]);
});

test('reduction card renders the shared peak markup under its own field', () => {
  const rows = [{ id: 'in1', tag: 'IN 1', label: 'Mic', gain: 0, input: true, mute: false }];
  const html = quickCards(view([{ id: 'in1', field: 'reduction', readOnly: true }], rows), t);
  const chunks = html.split('<article').slice(1).map(chunk => '<article' + chunk);
  const card = chunks.find(chunk => chunk.includes('data-id="in1"') && chunk.includes('data-field="reduction"'));
  assert.ok(card, 'expected a reduction article');
  assert.match(card, /<div class="peak"><span><\/span><div class="level" aria-hidden="true"><i><\/i><\/div><\/div>/);
  assert.match(card, /Gain reduction/, 'the caption names the reading');
  assert.doesNotMatch(card, /data-cmd=/, 'a reduction card exposes no write control');
});
