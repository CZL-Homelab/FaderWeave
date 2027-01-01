// SPDX-License-Identifier: AGPL-3.0-only
// Node-level tests for Studio numeric entry: the wetControls() markup in
// apps/studio/ambience.mjs and the editWet() draft handler it feeds.
//
// wetControls() is a pure string builder, so its markup is asserted at
// string level — no DOM is faked for it. editWet() only reads
// disabled / dataset / checked / value / valueAsNumber and calls
// target.matches('[data-...]'), so its dispatched targets are plain
// objects whose matches() mirrors attribute-presence selectors; that is
// the same surface submix.mjs passes from real input events.
//
// refreshWet() and programmeDraft() (hence submix.mjs's clamp/db
// helpers) need a real DOM (querySelector, previousElementSibling,
// document.createElement). Those are covered by the browser tests, not
// shimmed here: the tests below are skipped with that reason rather
// than inventing a DOM.
//
// The data-numeric marking asserted here is the contract in
// apps/console/numeric-entry.mjs: every range input opts in with
// data-numeric and a data-numeric-format ("db" | "plain" | "pan").
// Sends are dB levels, so they take "db" (which renders the -60 floor
// as -inf dB); delay/decay/feedback are bare ms or percent numbers,
// so they take "plain" (the "db" format would append " dB").

import assert from 'node:assert/strict';
import test from 'node:test';
import { editWet, newEarly, newEcho, newRoom, returns, wetControls } from '../apps/studio/ambience.mjs';

const model = lang => ({ lang, t: key => key });

// Extract the <input ...> tags from generated markup. Attribute order
// in the template is not part of the contract, so assertions below
// work on whole tags rather than fixed substrings.
const inputTags = html => [...html.matchAll(/<input\b[^>]*>/g)].map(match => match[0]);
const rangeTags = html => inputTags(html).filter(tag => tag.includes('type="range"'));
const attr = (tag, name) => {
  const match = tag.match(new RegExp(`\\b${name}="([^"]*)"`));
  return match ? match[1] : undefined;
};
const hasBareAttr = (tag, name) => new RegExp(`\\b${name}(?![-\\w])`).test(tag);

const FORMATS = ['db', 'plain', 'pan'];

for (const kind of returns) {
  test(`wetControls(${kind}) marks every range input for numeric entry`, () => {
    for (const lang of ['en', 'zh']) {
      const html = wetControls(model(lang), kind);
      const ranges = rangeTags(html);
      // 3 sends for every return, plus the kind's own field sliders.
      const expected = kind === 'early' ? 3 : kind === 'room' ? 5 : 7;
      assert.equal(ranges.length, expected, `${kind}/${lang}: range count`);
      for (const tag of ranges) {
        assert.ok(hasBareAttr(tag, 'data-numeric'),
          `${kind}/${lang}: range without data-numeric: ${tag}`);
        assert.ok(FORMATS.includes(attr(tag, 'data-numeric-format')),
          `${kind}/${lang}: range without a valid data-numeric-format: ${tag}`);
      }
      // Non-range inputs (the enable checkbox) never take numeric entry.
      for (const tag of inputTags(html).filter(tag => !tag.includes('type="range"')))
        assert.ok(!hasBareAttr(tag, 'data-numeric'),
          `${kind}/${lang}: non-range input marked data-numeric: ${tag}`);
    }
  });

  test(`wetControls(${kind}) uses db for sends and plain for ms/percent fields`, () => {
    const html = wetControls(model('en'), kind);
    for (const tag of rangeTags(html)) {
      const key = attr(tag, `data-${kind}-level`);
      assert.ok(key !== undefined, `${kind}: range without data-${kind}-level: ${tag}`);
      if (['0', '1', '2'].includes(key)) {
        assert.equal(attr(tag, 'data-numeric-format'), 'db',
          `${kind}: send ${key} must use the db format: ${tag}`);
      } else {
        assert.equal(attr(tag, 'data-numeric-format'), 'plain',
          `${kind}: field ${key} is ms or percent, not dB: ${tag}`);
      }
    }
  });
}

test('wetControls(early) has no field sliders, only sends', () => {
  const keys = rangeTags(wetControls(model('en'), 'early'))
    .map(tag => attr(tag, 'data-early-level'));
  assert.deepEqual(keys, ['0', '1', '2']);
});

// A dispatched input-like target. `selectors` lists the attribute
// selectors the target would match (e.g. '[data-room]'), mirroring
// what matches() does for the simple selectors editWet() uses.
const target = ({ selectors = [], dataset = {}, ...rest }) => ({
  disabled: false,
  matches: selector => selectors.includes(selector),
  dataset,
  ...rest
});

test('editWet rejects disabled targets without touching the draft', () => {
  const draft = newRoom();
  const cases = [
    target({ selectors: ['[data-room]'], checked: true, disabled: true }),
    target({ selectors: ['[data-room-tap]'], value: 'pre', disabled: true }),
    target({ selectors: ['[data-room-level]'], dataset: { roomLevel: 'delayMs' }, valueAsNumber: 42, disabled: true }),
    target({ selectors: ['[data-room-level]'], dataset: { roomLevel: '0' }, valueAsNumber: -20, disabled: true })
  ];
  for (const t of cases) {
    assert.equal(editWet(t, 'room', draft), false);
    assert.deepEqual(draft, newRoom());
  }
});

test('editWet toggles enabled from the checkbox regardless of prior state', () => {
  const draft = newRoom();
  assert.equal(editWet(target({ selectors: ['[data-room]'], checked: true }), 'room', draft), true);
  assert.equal(draft.enabled, true);
  assert.equal(editWet(target({ selectors: ['[data-room]'], checked: false }), 'room', draft), true);
  assert.equal(draft.enabled, false);
});

test('editWet rejects fields, sends and taps while the return is disabled', () => {
  const draft = newEcho();
  const cases = [
    target({ selectors: ['[data-echo-tap]'], value: 'pre' }),
    target({ selectors: ['[data-echo-level]'], dataset: { echoLevel: 'sameMs' }, valueAsNumber: 99 }),
    target({ selectors: ['[data-echo-level]'], dataset: { echoLevel: '1' }, valueAsNumber: -30 })
  ];
  for (const t of cases) {
    assert.equal(editWet(t, 'echo', draft), false);
    assert.deepEqual(draft, newEcho());
  }
});

test('editWet applies field and send edits from valueAsNumber', () => {
  const draft = newRoom();
  draft.enabled = true;
  // valueAsNumber is the source; a stale string value must not win.
  assert.equal(editWet(target({
    selectors: ['[data-room-level]'], dataset: { roomLevel: 'delayMs' },
    value: '999', valueAsNumber: 42
  }), 'room', draft), true);
  assert.equal(draft.delayMs, 42);
  assert.equal(editWet(target({
    selectors: ['[data-room-level]'], dataset: { roomLevel: 'decay' }, valueAsNumber: 80
  }), 'room', draft), true);
  assert.equal(draft.decay, 80);
  assert.equal(editWet(target({
    selectors: ['[data-room-level]'], dataset: { roomLevel: '2' }, valueAsNumber: -33
  }), 'room', draft), true);
  assert.equal(draft.sends[2], -33);
  assert.deepEqual(draft.sends.slice(0, 2), [-15, -15]);
});

test('editWet applies echo field edits and the pre/post tap', () => {
  const draft = newEcho();
  draft.enabled = true;
  for (const [key, value] of [['sameMs', 150], ['crossMs', 260], ['sameFeedback', 40], ['crossFeedback', 5]]) {
    assert.equal(editWet(target({
      selectors: ['[data-echo-level]'], dataset: { echoLevel: key }, valueAsNumber: value
    }), 'echo', draft), true);
    assert.equal(draft[key], value);
  }
  assert.equal(editWet(target({ selectors: ['[data-echo-tap]'], value: 'pre' }), 'echo', draft), true);
  assert.equal(draft.pre, true);
  assert.equal(editWet(target({ selectors: ['[data-echo-tap]'], value: 'post' }), 'echo', draft), true);
  assert.equal(draft.pre, false);
});

test('editWet rejects unknown level keys and non-control targets', () => {
  const draft = newEarly();
  draft.enabled = true;
  // early has no field sliders: any non-send level key is unknown.
  assert.equal(editWet(target({
    selectors: ['[data-early-level]'], dataset: { earlyLevel: 'decay' }, valueAsNumber: 10
  }), 'early', draft), false);
  assert.equal(editWet(target({ selectors: [], valueAsNumber: 10 }), 'early', draft), false);
  assert.deepEqual(draft, { ...newEarly(), enabled: true });
  // A send edit on early still applies.
  assert.equal(editWet(target({
    selectors: ['[data-early-level]'], dataset: { earlyLevel: '1' }, valueAsNumber: -9
  }), 'early', draft), true);
  assert.equal(draft.sends[1], -9);
});

test('editWet does not let a level key for another kind through', () => {
  const draft = newRoom();
  draft.enabled = true;
  // dataset keyed for echo, dispatched against room: no roomLevel, no match.
  assert.equal(editWet(target({
    selectors: ['[data-room-level]'], dataset: { echoLevel: 'sameMs' }, valueAsNumber: 99
  }), 'room', draft), false);
  assert.deepEqual(draft, { ...newRoom(), enabled: true });
});

// refreshWet(root, kind, draft, allowed, lang) walks a real DOM tree
// (querySelector / querySelectorAll / previousElementSibling /
// setAttribute). Exercising it here would mean faking a DOM, which
// these tests deliberately avoid; it is covered by the Studio browser
// tests. Recorded as a skip so the gap is visible, not silent.
test('refreshWet syncs sliders and outputs', { skip: 'refreshWet requires a real DOM; covered by browser tests' }, () => {});

// submix.mjs's clamp() / db() helpers are module-private: programmeDraft
// is the only export, and it builds its root with
// document.createElement at call time, so it cannot be imported or
// exercised in Node without a DOM. Nothing is shimmed for them here;
// their behaviour is covered by the Studio browser tests.
test('submix clamp/db helpers', { skip: 'clamp/db are not exported and programmeDraft needs a DOM; covered by browser tests' }, () => {});
