// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { interviewMix } from '../apps/studio/interview.mjs';
import { sendImpact, sendPreview } from '../apps/studio/send-preview.mjs';
import { studioMix } from '../packages/routes/studio.mjs';

const unit = () => { const mix = studioMix(1, 1, true); mix.edges[0].enabled = true; return mix; };
const up6 = new Map([['bus.A1', 6]]);

function preview(mix, input = 'in1', flips, gains) {
  const saved = structuredClone(mix), { rows } = sendPreview(mix, input, flips, gains);
  const offset = mix.inputs.findIndex(item => item.id === input) * mix.buses.length;
  const impacts = rows.map((row, j) => {
    const got = sendImpact(row), a = row.before, b = row.after;
    const ab = a.reason === 'open', bb = b.reason === 'open';
    const change = ab && bb ? (a.levels.every((v, i) => v === b.levels[i]) ? 'same' : 'level')
      : ab ? 'closed' : bb ? 'opened' : 'blocked';
    assert.equal(got.change, change);
    if (!ab || !bb) { assert.equal(got.delta, null); return got; }
    assert.ok(Array.isArray(got.delta) && got.delta.length === 2);
    got.delta.forEach((value, i) => {
      if (a.levels[i] === 0 && b.levels[i] === 0) assert.equal(value, null);
      else {
        const original=mix.edges[offset+j].gain;
        assert.ok(Math.abs(value-((gains?.get(row.id) ?? original)-original))<1e-9);
      }
    });
    return got;
  });
  assert.deepEqual(mix, saved);
  return { rows, impacts };
}

test('sendImpact classifies real sendPreview rows and keeps the graph intact', () => {
  const pan = unit();
  pan.inputs[0].pan = 100;
  const panOut = preview(pan, 'in1', undefined, up6);
  const panImpact = panOut.impacts[0];
  assert.deepEqual([panImpact.change, panImpact.delta[0], Math.round(panImpact.delta[1])], ['level', null, 6]);
});

test('an open path can be very quiet while an individual -60 dB setting blocks it', () => {
  const weak = unit();
  weak.inputs[0].gain = weak.buses[0].gain = -59;
  const weakOut = preview(weak, 'in1', undefined, up6);
  assert.ok(weakOut.rows[0].before.levels.every(v => v > 0 && v < 1e-5) && weakOut.impacts[0].delta.every(v => Math.abs(v - 6) < 1e-9));

  const fader = unit(), send = unit();
  fader.inputs[0].gain = -60;
  send.edges[0].gain = -60;
  const floor = [fader, send].map(mix => preview(mix, 'in1', undefined, up6).impacts[0]);
  assert.deepEqual(floor.flatMap(i => [i.change, i.delta]), ['blocked', null, 'opened', null]);
});

test('connection edits do not override mute or missing assignments', () => {
  const mute = studioMix(1, 1, true);
  mute.inputs[0].mute = true;
  const cases = [
    [mute, ['blocked', null]], [unit(), ['closed', null]],
    [studioMix(1, 1, true), ['opened', null]], [studioMix(1, 1), ['blocked', null]],
  ];
  for (const [mix, expected] of cases) {
    const [impact] = preview(mix, 'in1', new Set(['bus.A1'])).impacts;
    assert.deepEqual([impact.change, impact.delta], expected);
  }
});

test('the Interview isolation rule is independent of the matrix delta', () => {
  const fixedGuest = interviewMix();
  fixedGuest.edges[fixedGuest.buses.length + 2].enabled = true;
  const fixedGuestOut = preview(fixedGuest, fixedGuest.inputs[1].id, undefined, new Map([[fixedGuest.buses[2].id, 6]]));
  assert.deepEqual([fixedGuestOut.rows[2].isolation, fixedGuestOut.impacts[2].change], ['listenerSelf', 'level']);
});

test('the last 8x8 input can have all five outcomes at the same time', () => {
  const eight = studioMix(8, 8, true, 'Potato'), base = 7 * 8;
  eight.buses[0].mute = true;
  eight.buses[1].gain = -60;
  for (const j of [2, 4, 5, 6, 7]) eight.edges[base + j].enabled = true;
  const eightOut = preview(eight, 'in8', new Set([eight.buses[3].id, eight.buses[4].id]),
    new Map([[eight.buses[2].id, 6], [eight.buses[7].id, -6]]));
  assert.deepEqual(new Set(eightOut.impacts.map(impact => impact.change)),
    new Set(['blocked', 'opened', 'closed', 'level', 'same']));
});
