// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { createDom, fire } from './canvas-dom-shim.mjs';
import { bindNumericEntries, refreshNumericEntries } from '../apps/console/numeric-entry.mjs';

function setup(t) {
  const { doc, body, uninstall } = createDom();
  t.after(uninstall);
  return { doc, body };
}

function range(body, { min = -60, max = 12, step = '0.1', value = '-6', format = 'db',
  numeric = true, disabled = false, label = 'Gain' } = {}) {
  const input = body.ownerDocument.createElement('input');
  input.setAttribute('type', 'range');
  input.setAttribute('min', String(min));
  input.setAttribute('max', String(max));
  input.setAttribute('step', String(step));
  input.setAttribute('aria-label', label);
  if (numeric) input.setAttribute('data-numeric', '');
  if (format) input.setAttribute('data-numeric-format', format);
  input.value = String(value);
  if (disabled) input.disabled = true;
  body.append(input);
  return input;
}

function openEditor(t, body, input) {
  const entry = body.querySelector('.numeric-entry');
  fire(entry, 'click');
  const editor = body.querySelector('.numeric-editor');
  assert.ok(editor, 'editor should open');
  assert.equal(editor.tagName, 'input');
  assert.equal(editor.type, 'text');
  return editor;
}

test('bind inserts one entry after a marked range, none for unmarked ranges', t => {
  const { body } = setup(t);
  const marked = range(body);
  const unmarked = range(body, { numeric: false, value: '0' });
  const bound = bindNumericEntries(body);
  assert.equal(bound.length, 1);
  assert.equal(bound[0].input, marked);
  const entries = body.querySelectorAll('.numeric-entry');
  assert.equal(entries.length, 1);
  assert.equal(entries[0].previousElementSibling ?? entries[0].parentNode.childNodes[entries[0].parentNode.childNodes.indexOf(entries[0]) - 1], marked);
  assert.equal(entries[0].textContent, '-6 dB');
  assert.equal(entries[0].hidden, false);
  // Rebinding is a no-op.
  assert.deepEqual(bindNumericEntries(body), []);
  assert.equal(body.querySelectorAll('.numeric-entry').length, 1);
  assert.ok(unmarked.isConnected);
});

test('disabled ranges get a hidden entry and clicking it opens no editor', t => {
  const { body } = setup(t);
  range(body, { disabled: true });
  bindNumericEntries(body);
  const entry = body.querySelector('.numeric-entry');
  assert.ok(entry);
  assert.equal(entry.hidden, true);
  fire(entry, 'click');
  assert.equal(body.querySelector('.numeric-editor'), null);
});

test('clicking the entry opens an editor pre-filled, Enter commits snapped value once', t => {
  const { body } = setup(t);
  const input = range(body, { value: '-6' });
  bindNumericEntries(body);
  const events = [];
  input.addEventListener('input', () => events.push('input'));
  input.addEventListener('change', () => events.push('change'));
  const editor = openEditor(t, body, input);
  assert.equal(editor.value, '-6');
  assert.equal(body.querySelector('.numeric-entry').hidden, true);
  editor.value = ' -4.24 dB ';
  fire(editor, 'keydown', { key: 'Enter' });
  assert.equal(input.value, '-4.2'); // snapped to step 0.1
  assert.deepEqual(events, ['input', 'change']);
  assert.equal(body.querySelector('.numeric-editor'), null);
  assert.equal(body.querySelector('.numeric-entry').hidden, false);
  assert.equal(body.querySelector('.numeric-entry').textContent, '-4.2 dB');
});

test('Enter with the current value dispatches no events', t => {
  const { body } = setup(t);
  const input = range(body, { value: '-6' });
  bindNumericEntries(body);
  const events = [];
  input.addEventListener('input', () => events.push('input'));
  input.addEventListener('change', () => events.push('change'));
  const editor = openEditor(t, body, input);
  editor.value = '-6';
  fire(editor, 'keydown', { key: 'Enter' });
  assert.deepEqual(events, []);
  assert.equal(input.value, '-6');
});

test('Esc cancels, restoring the slider value with no dispatch', t => {
  const { body } = setup(t);
  const input = range(body, { value: '-6' });
  bindNumericEntries(body);
  const events = [];
  input.addEventListener('input', () => events.push('input'));
  input.addEventListener('change', () => events.push('change'));
  const editor = openEditor(t, body, input);
  editor.value = '0';
  fire(editor, 'keydown', { key: 'Escape' });
  assert.equal(input.value, '-6');
  assert.deepEqual(events, []);
  assert.equal(body.querySelector('.numeric-editor'), null);
  assert.equal(editor.isConnected, false);
  assert.equal(body.querySelector('.numeric-entry').textContent, '-6 dB');
});

for (const raw of ['99', '-61', 'loud', '']) {
  test(`commit rejects ${JSON.stringify(raw)} and leaves the slider unchanged`, t => {
    const { doc, body } = setup(t);
    const input = range(body, { value: '-6' });
    bindNumericEntries(body);
    const events = [];
    input.addEventListener('input', () => events.push('input'));
    input.addEventListener('change', () => events.push('change'));
    const editor = openEditor(t, body, input);
    editor.value = raw;
    fire(editor, 'keydown', { key: 'Enter' });
    assert.equal(input.value, '-6');
    assert.deepEqual(events, []);
    assert.equal(body.querySelector('.numeric-editor'), null);
    assert.equal(doc.activeElement, input); // focus returns to the slider
    assert.equal(body.querySelector('.numeric-entry').textContent, '-6 dB');
  });
}

test('db format shows −∞ dB at -60 and plain/pan formats render correctly', t => {
  const { body } = setup(t);
  range(body, { value: '-60', label: 'dB' });
  range(body, { min: 0, max: 1, step: '0.1', value: '0.5', format: 'plain', label: 'plain' });
  range(body, { min: -100, max: 100, step: '1', value: '-40', format: 'pan', label: 'left' });
  range(body, { min: -100, max: 100, step: '1', value: '0', format: 'pan', label: 'centre' });
  range(body, { min: -100, max: 100, step: '1', value: '25', format: 'pan', label: 'right' });
  bindNumericEntries(body);
  assert.deepEqual(
    body.querySelectorAll('.numeric-entry').map(e => e.textContent),
    ['−∞ dB', '0.5', 'L40', 'C', 'R25']);
});

test('refreshNumericEntries syncs entry text after direct input.value assignment', t => {
  const { body } = setup(t);
  const input = range(body, { value: '-6' });
  bindNumericEntries(body);
  const entry = body.querySelector('.numeric-entry');
  input.value = '-3.5'; // no event, as syncValues does
  refreshNumericEntries(body);
  assert.equal(entry.textContent, '-3.5 dB');
  input.value = '-60';
  refreshNumericEntries(body);
  assert.equal(entry.textContent, '−∞ dB');
});
