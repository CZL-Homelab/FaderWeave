// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import { createDom, fire } from './canvas-dom-shim.mjs';
import { bindNumericEntries, refreshNumericEntries } from '../apps/console/numeric-entry.mjs';
import { faderDb, faderPosition } from '../packages/routes/mix.mjs';

const pos = db => Math.round(faderPosition(db) * 1000);

function setup(t) {
  const { doc, body, uninstall } = createDom();
  t.after(uninstall);
  return { doc, body };
}

function fader(body, { dbValue = -6, disabled = false, label = 'Gain' } = {}) {
  const input = body.ownerDocument.createElement('input');
  input.setAttribute('type', 'range');
  input.setAttribute('min', '0');
  input.setAttribute('max', '1000');
  input.setAttribute('step', '1');
  input.setAttribute('aria-label', label);
  input.setAttribute('data-numeric', '');
  input.setAttribute('data-numeric-format', 'fader');
  input.value = String(pos(dbValue));
  if (disabled) input.disabled = true;
  body.append(input);
  return input;
}

function openEditor(body) {
  const entry = body.querySelector('.numeric-entry');
  fire(entry, 'click');
  const editor = body.querySelector('.numeric-editor');
  assert.ok(editor, 'editor should open');
  return { entry, editor };
}

function track(input) {
  const events = [];
  input.addEventListener('input', () => events.push('input'));
  input.addEventListener('change', () => events.push('change'));
  return events;
}

test('round-trip: faderDb(faderPosition(db)) === db for -60..12 step 0.1', () => {
  for (let tenths = -600; tenths <= 120; tenths++) {
    const db = tenths / 10;
    assert.equal(faderDb(faderPosition(db)), db, `db=${db}`);
  }
});

test('fader entry displays dB, not raw position', t => {
  const { body } = setup(t);
  fader(body, { dbValue: -6 });
  fader(body, { dbValue: 0 });
  fader(body, { dbValue: -60 });
  fader(body, { dbValue: 12 });
  bindNumericEntries(body);
  assert.deepEqual(
    [...body.querySelectorAll('.numeric-entry')].map(e => e.textContent),
    ['-6 dB', '0 dB', '−∞ dB', '12 dB']);
});

test('Enter commits typed dB as position once, through input then change', t => {
  const { body } = setup(t);
  const input = fader(body, { dbValue: -6 });
  bindNumericEntries(body);
  const events = track(input);
  const { editor } = openEditor(body);
  assert.equal(editor.value, '-6'); // pre-filled with dB, not position 654
  editor.value = '-6.5';
  fire(editor, 'keydown', { key: 'Enter' });
  assert.equal(input.value, String(pos(-6.5)));
  assert.equal(faderDb(+input.value / 1000), -6.5);
  assert.deepEqual(events, ['input', 'change']);
  assert.equal(body.querySelector('.numeric-editor'), null);
  assert.equal(body.querySelector('.numeric-entry').textContent, '-6.5 dB');
});

test('commit accepts +3 and snaps -4.24 to 0.1 dB', t => {
  const { body } = setup(t);
  const input = fader(body, { dbValue: -6 });
  bindNumericEntries(body);
  const events = track(input);
  const { editor } = openEditor(body);
  editor.value = '+3';
  fire(editor, 'keydown', { key: 'Enter' });
  assert.equal(input.value, String(pos(3)));
  assert.deepEqual(events, ['input', 'change']);
  const again = openEditor(body);
  assert.equal(again.editor.value, '3');
  again.editor.value = '-4.24';
  fire(again.editor, 'keydown', { key: 'Enter' });
  assert.equal(input.value, String(pos(-4.2)));
  assert.deepEqual(events, ['input', 'change', 'input', 'change']);
});

for (const raw of ['13', '12.1', '-61', '-60.1', 'loud', '']) {
  test(`commit rejects ${JSON.stringify(raw)} without clamping or writing`, t => {
    const { doc, body } = setup(t);
    const input = fader(body, { dbValue: -6 });
    bindNumericEntries(body);
    const events = track(input);
    const { editor } = openEditor(body);
    editor.value = raw;
    fire(editor, 'keydown', { key: 'Enter' });
    assert.equal(input.value, String(pos(-6)));
    assert.deepEqual(events, []);
    assert.equal(body.querySelector('.numeric-editor'), null);
    assert.equal(body.querySelector('.numeric-entry').textContent, '-6 dB');
    assert.equal(doc.activeElement, input); // focus returns to the slider
  });
}

test('boundaries -60 and 12 commit', t => {
  const { body } = setup(t);
  const input = fader(body, { dbValue: -6 });
  bindNumericEntries(body);
  const events = track(input);
  const low = openEditor(body);
  low.editor.value = '-60';
  fire(low.editor, 'keydown', { key: 'Enter' });
  assert.equal(input.value, '0');
  const high = openEditor(body);
  high.editor.value = '12';
  fire(high.editor, 'keydown', { key: 'Enter' });
  assert.equal(input.value, '1000');
  assert.deepEqual(events, ['input', 'change', 'input', 'change']);
});

test('Enter with the current dB dispatches no events', t => {
  const { body } = setup(t);
  const input = fader(body, { dbValue: -6 });
  bindNumericEntries(body);
  const events = track(input);
  const { editor } = openEditor(body);
  editor.value = '-6';
  fire(editor, 'keydown', { key: 'Enter' });
  assert.deepEqual(events, []);
  assert.equal(input.value, String(pos(-6)));
});

test('Esc cancels, restoring the dB display with no dispatch', t => {
  const { doc, body } = setup(t);
  const input = fader(body, { dbValue: -6 });
  bindNumericEntries(body);
  const events = track(input);
  const { editor } = openEditor(body);
  editor.value = '0';
  fire(editor, 'keydown', { key: 'Escape' });
  assert.equal(input.value, String(pos(-6)));
  assert.deepEqual(events, []);
  assert.equal(editor.isConnected, false);
  assert.equal(body.querySelector('.numeric-entry').textContent, '-6 dB');
  assert.equal(doc.activeElement, input);
});

test('Enter during IME composition does not commit', t => {
  const { body } = setup(t);
  const input = fader(body, { dbValue: -6 });
  bindNumericEntries(body);
  const events = track(input);
  const { editor } = openEditor(body);
  editor.value = '-3';
  // The shim's fire() forces isComposing:false, so dispatch directly.
  editor.dispatchEvent({ type: 'keydown', key: 'Enter', isComposing: true });
  assert.ok(editor.isConnected, 'editor stays open during composition');
  assert.equal(input.value, String(pos(-6)));
  assert.deepEqual(events, []);
  fire(editor, 'keydown', { key: 'Enter' });
  assert.equal(input.value, String(pos(-3)));
  assert.deepEqual(events, ['input', 'change']);
});

test('disabled fader gets a hidden entry and clicking it opens no editor', t => {
  const { body } = setup(t);
  fader(body, { disabled: true });
  bindNumericEntries(body);
  const entry = body.querySelector('.numeric-entry');
  assert.ok(entry);
  assert.equal(entry.hidden, true);
  fire(entry, 'click');
  assert.equal(body.querySelector('.numeric-editor'), null);
});

test('refreshNumericEntries syncs the entry after direct slider.value writes', t => {
  const { body } = setup(t);
  const input = fader(body, { dbValue: -6 });
  bindNumericEntries(body);
  const entry = body.querySelector('.numeric-entry');
  input.value = String(pos(-3.5)); // as syncValues does, no event
  refreshNumericEntries(body);
  assert.equal(entry.textContent, '-3.5 dB');
  input.value = '0';
  refreshNumericEntries(body);
  assert.equal(entry.textContent, '−∞ dB');
});

test('source contract: ui.mjs marks the vertical fader as a fader entry', () => {
  const ui = readFileSync(new URL('../apps/console/ui.mjs', import.meta.url), 'utf8');
  const tag = ui.match(/<input[^>]*data-field="fader"[^>]*>/);
  assert.ok(tag, 'vertical fader input exists');
  assert.match(tag[0], /data-numeric(?!-)/, 'fader is marked data-numeric');
  assert.match(tag[0], /data-numeric-format="fader"/);
  assert.match(tag[0], /min="0" max="1000" step="1"/);
});

test('source contract: numeric-entry handles fader with [-60,12] rejection, not clamp', () => {
  const src = readFileSync(new URL('../apps/console/numeric-entry.mjs', import.meta.url), 'utf8');
  assert.match(src, /fader:\s*\{[^}]*domain:\s*\[\s*-60,\s*12\s*\]/s);
  assert.match(src, /snap:\s*value\s*=>\s*Math\.round\(value \* 10\) \/ 10/);
  assert.match(src, /exact:\s*true/);
  assert.match(src, /toPosition:\s*value\s*=>\s*Math\.round\(faderPosition\(value\) \* 1000\)/);
  assert.match(src, /input\.dataset\.numericExact\s*=\s*String\(snapped\)/);
  assert.match(src, /input\.dataset\.numericDb\s*!==\s*undefined/);
  // Domain check runs before any conversion and rejects instead of clamping.
  const domainCheck = src.indexOf('value < lo || value > hi');
  const conversion = src.indexOf('format.exact');
  assert.ok(domainCheck > 0 && conversion > domainCheck, 'domain rejection precedes conversion');
  assert.match(src, /event\.isComposing \|\| event\.keyCode === 229/);
});

test('typed near-floor dB commits exactly, even when the position rounds to 0', t => {
  // The 0..1000 position is lossy near the floor: -59.9/-59.8 round to
  // position 0 (i.e. -60/-inf). The model value must keep the typed dB.
  assert.equal(pos(-59.9), 0);
  assert.equal(pos(-59.8), 0);
  assert.equal(faderDb(pos(-59.9) / 1000), -60);
  const { body } = setup(t);
  const input = fader(body, { dbValue: -6 });
  bindNumericEntries(body);
  const seen = [];
  input.addEventListener('input', () => seen.push(input.dataset.numericExact));
  const events = track(input);
  for (const typed of ['-59.9', '-59.8', '-59.5', '-59', '-60', '12']) {
    seen.length = 0;
    events.length = 0;
    const { editor } = openEditor(body);
    editor.value = typed;
    fire(editor, 'keydown', { key: 'Enter' });
    assert.deepEqual(seen, [typed], `${typed} must commit exactly once with the typed dB`);
    assert.deepEqual(events, ['input', 'change'], `${typed} dispatches input then change once`);
    assert.equal(input.value, String(pos(Number(typed))), `${typed} slider shows only the nearest position`);
    assert.equal(input.dataset.numericExact, typed, 'exact value stays readable until edit() consumes it');
  }
});

test('retyping the displayed exact gain dispatches nothing', t => {
  const { body } = setup(t);
  const input = fader(body, { dbValue: -6 });
  input.dataset.numericDb = '-6';
  bindNumericEntries(body);
  const events = track(input);
  const { editor } = openEditor(body);
  assert.equal(editor.value, '-6');
  fire(editor, 'keydown', { key: 'Enter' });
  assert.deepEqual(events, []);
});

test('source contract: app.mjs converts fader input and refreshes entries after syncValues writes', () => {
  const app = readFileSync(new URL('../apps/console/app.mjs', import.meta.url), 'utf8');
  assert.match(app, /field === 'fader' \? faderDb\(\+slider\.value \/ 1000\)/);
  // Typed commits carry the exact dB in data-numeric-exact, consumed once;
  // syncValues publishes the authoritative model gain for display.
  assert.match(app, /slider\.dataset\.numericExact !== undefined/);
  assert.match(app, /delete slider\.dataset\.numericExact/);
  const sync = app.slice(app.indexOf('function syncValues()'), app.indexOf('function focusKey()'));
  assert.match(sync, /slider\.dataset\.numericDb = String\(item\.gain\)/);
  assert.match(sync, /slider\.value = Math\.round\(pos \* 1000\)/);
  assert.match(sync, /refreshNumericEntries\(document\)/);
  assert.ok(sync.indexOf('refreshNumericEntries(document)') > sync.indexOf('slider.value = Math.round(pos * 1000)'),
    'refresh runs after the direct slider.value write');
});
