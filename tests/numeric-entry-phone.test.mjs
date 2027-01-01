// SPDX-License-Identifier: AGPL-3.0-only
// Source-contract tests for tap-to-type phone gain entry.
// phone.mjs is a top-level page script (location/history/navigator, a
// <template> clone, and sendControl's `button:focus-visible` query), so the
// canvas-dom-shim cannot load it; these tests pin the markup and the
// guard/validation/request contract instead of simulating a browser.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

const html = readFileSync(new URL('../apps/remote/index.html', import.meta.url), 'utf8');
const phone = readFileSync(new URL('../apps/remote/phone.mjs', import.meta.url), 'utf8');

function between(source, start, end) {
  const from = source.indexOf(start);
  assert.notEqual(from, -1, `missing ${start}`);
  const to = end ? source.indexOf(end, from + start.length) : -1;
  assert.notEqual(to, -1, `missing ${end} after ${start}`);
  return source.slice(from, to);
}
const count = (source, needle) => source.split(needle).length - 1;

test('card template has an editable gain readout between the steppers', () => {
  const template = between(html, '<template id="card">', '</template>');
  const trim = between(template, '<div class="trim">', '</div>');
  const down = trim.indexOf('data-action="down"');
  const gain = trim.indexOf('data-gain');
  const editor = trim.indexOf('data-gain-editor');
  const up = trim.indexOf('data-action="up"');
  assert.ok(down >= 0 && gain > down && editor > gain && up > editor,
    'down, gain readout, gain editor and up stay in stepper order');
  assert.match(trim, /<button[^>]*\bdata-gain\b[^>]*>/, 'gain readout is a tappable button');
  assert.doesNotMatch(trim, /<output[^>]*\bdata-gain\b/, 'the old <output> readout is replaced');
  assert.match(trim, /<input[^>]*type="text"[^>]*\bdata-gain-editor\b[^>]*inputmode="decimal"[^>]*\bhidden\b[^>]*>/,
    'editor input starts hidden, decimal, and keeps data-gain-editor');
});

test('card template pairs a hidden sign toggle with the editor', () => {
  const template = between(html, '<template id="card">', '</template>');
  const trim = between(template, '<div class="trim">', '</div>');
  const editor = trim.indexOf('data-gain-editor');
  const sign = trim.indexOf('data-gain-sign');
  const up = trim.indexOf('data-action="up"');
  assert.ok(editor >= 0 && sign > editor && up > sign,
    'the sign toggle sits between the editor and the up stepper');
  const tag = trim.match(/<button[^>]*\bdata-gain-sign\b[^>]*>/)[0];
  assert.match(tag, /\btype="button"/, 'the sign toggle is a plain button');
  assert.match(tag, /\baria-pressed="false"/, 'the sign toggle starts unpressed');
  assert.match(tag, /\bhidden\b/, 'the sign toggle starts hidden with the editor');
  assert.doesNotMatch(tag, /data-action/, 'the sign toggle is never a stepper action');
  assert.match(trim, /<button[^>]*\bdata-gain-sign\b[^>]*>\u2212<\/button>/,
    'the label is the Unicode minus used by the dB readout');
});

test('paint() still writes the gain span and disables the readout with the steppers', () => {
  const update = between(phone, 'function update(', 'function levels(');
  assert.match(update, /gain\.querySelector\('span'\)\.textContent = db\(row\.gain\)/);
  assert.match(update, /gain\.disabled = disabled;/);
});

test('opening the editor guards on edit/lock/writable and pre-fills the raw gain', () => {
  const open = between(phone, 'function openGainEditor(', 'function closeGainEditor(');
  for (const guard of ['gainEditor || locked', '!fresh(session)', 'session.edit', '!row.writable', 'readout.disabled'])
    assert.ok(open.includes(guard), `openGainEditor guards on ${guard}`);
  // Parseable form: -60 at the floor, never the "−∞" display string.
  assert.match(open, /editor\.value = String\(row\.gain\);/);
  assert.doesNotMatch(open, /db\(row\.gain\)/, 'pre-fill must not use the display formatter');
  assert.match(open, /readout\.hidden = true;/);
  assert.match(open, /editor\.hidden = false;/);
  assert.match(open, /sign\.hidden = false;/, 'the sign toggle opens with the editor');
  assert.match(open, /sign\.setAttribute\('aria-pressed', String\(row\.gain < 0\)\);/,
    'aria-pressed reflects the pre-filled sign');
  assert.match(open, /editor\.focus\(\{preventScroll:true\}\)/);
  assert.match(open, /editor\.select\(\)/);
});

test('Enter validates [-60, 12] and rejects, never clamps, before any request', () => {
  const close = between(phone, 'function closeGainEditor(', 'function card()');
  assert.match(close, /const value = parseGain\(editor\.value\);/);
  assert.match(close, /!Number\.isFinite\(value\) \|\| value < -60 \|\| value > 12/);
  // The invalid branch restores the authoritative value and returns.
  assert.match(close, /readout\.querySelector\('span'\)\.textContent = db\(row\.gain\);/);
  assert.match(close, /sendControl\(session,row,'gain-set',value\)/,
    'typed commits send the absolute gain-set field');
  assert.doesNotMatch(close, /sendControl\(session,row,'gain',value\)/,
    'typed commits do not use the ±1 dB gain field');
  assert.ok(close.indexOf('value < -60') < close.indexOf('sendControl(session,row,\'gain-set\',value)'),
    'range validation precedes the shared send');
  assert.doesNotMatch(close, /Math\.(min|max)\(/, 'typed values are never clamped');
  assert.doesNotMatch(close, /request\(/, 'typed commits never bypass sendControl');
  assert.ok(close.indexOf('editor.hidden = true;') < close.indexOf('sendControl(session,row,'),
    'editor is closed before the shared send');
  assert.match(close, /readout\.hidden = false;/);
  assert.match(close, /readout\.focus\(\{preventScroll:true\}\)/);
  assert.match(close, /sign\.hidden = true;/, 'the sign toggle hides with the editor');
});

test('parseGain accepts decimals only', () => {
  const parse = between(phone, 'function parseGain(', 'function openGainEditor(');
  assert.ok(parse.includes('^[+-]?(?:\\d+\\.?\\d*|\\.\\d+)$'), 'decimal-only pattern');
  assert.match(parse, /return NaN;/);
});

test('typed commits and steppers share one guarded sendControl request', () => {
  assert.equal(count(phone, "request(peer,'control'"), 1, 'exactly one control request site');
  const send = between(phone, 'async function sendControl(', '\nfunction control(');
  for (const guard of ['!fresh(peer)', '!peer.view', '!row.writable', 'locked', 'peer.edit'])
    assert.ok(send.includes(guard), `sendControl guards on ${guard}`);
  assert.match(send, /value === row\[field\]\) return;/);
  assert.match(send, /const seq = \+\+peer\.seq;/);
  assert.match(send, /\{seq,run,revision,id:row\.id,field,value\}/);
  assert.match(send, /setTimeout\(\(\)=>\{[\s\S]*?disconnect\('stale'\)/, 'edit timeout still disconnects');
  assert.match(send, /},8000\)/);
  assert.match(send, /result\.status === 401 \|\| result\.status === 403/);
  assert.match(send, /settle\(peer\);\s*paint\(\);/, 'authoritative paint() follows the ack');
  const control = between(phone, '\nfunction control(', "$('form').addEventListener");
  assert.match(control, /sendControl\(peer,row,'mute',!row\.mute\)/);
  assert.match(control, /sendControl\(peer,row,'gain',Math\.min\(12,Math\.max\(-60,row\.gain\+\(action === 'up' \? 1 : -1\)\)\)\)/);
  // Steppers keep the ±1 dB 'gain' field; only the typed editor uses 'gain-set'.
  assert.equal(count(phone, "sendControl(session,row,'gain-set',value)"), 1,
    'exactly one typed gain-set commit site');
  assert.equal(count(phone, "sendControl(session,row,'gain',value)"), 0,
    'no typed commit uses the gain stepper field');
});

test('editor keys commit on Enter, cancel on Escape/blur, and ignore IME composition', () => {
  const card = between(phone, 'function card()', 'function update(');
  assert.match(card, /if \(!key\) continue;/, 'the [data-gain] button is not treated as an action');
  assert.match(card, /event\.isComposing \|\| event\.keyCode === 229/);
  assert.match(card, /event\.key === 'Enter' \|\| event\.key === 'Escape'/);
  assert.match(card, /closeGainEditor\(event\.key === 'Enter'\)/);
  assert.match(card, /addEventListener\('blur', \(\) => closeGainEditor\(false\)\)/);
});

test('the sign toggle flips the leading minus locally and never commits', () => {
  const toggle = between(phone, 'function toggleGainSign(', 'function card()');
  assert.ok(toggle.includes('/^[-\\u2212]/.test(editor.value)'),
    'a leading ASCII or Unicode minus counts as negative');
  assert.match(toggle, /editor\.value\.slice\(1\)/, 'toggling off removes the leading sign');
  assert.match(toggle, /'-' \+ editor\.value/, 'toggling on prepends the minus');
  assert.match(toggle, /sign\.setAttribute\('aria-pressed', String\(!negative\)\);/,
    'aria-pressed follows the current text sign');
  assert.match(toggle, /editor\.focus\(\{preventScroll:true\}\);/, 'focus stays in the editor');
  assert.doesNotMatch(toggle, /sendControl\(/, 'the toggle never sends a request');
  assert.doesNotMatch(toggle, /request\(/, 'the toggle never bypasses sendControl');
  assert.doesNotMatch(toggle, /closeGainEditor\(/, 'the toggle never closes the editor');
  assert.doesNotMatch(toggle, /parseGain\(/, 'the toggle never validates the value');
});

test('card() binds the sign toggle without entering the action-icon loop', () => {
  const card = between(phone, 'function card()', 'function update(');
  assert.match(card, /if \(!key\) continue;/,
    'buttons without data-action keep their own identity: the sign toggle stays out of the icon loop');
  assert.match(card, /sign\.addEventListener\('pointerdown', event => event\.preventDefault\(\)\)/,
    'pointerdown keeps focus in the editor while the toggle is pressed');
  const bind = card.match(/sign\.addEventListener\('click', \(\) => \{[\s\S]*?\}\);\s*return el;/);
  assert.ok(bind, 'the click listener is the last binding before the card is returned');
  assert.match(bind[0], /gainEditor && gainEditor\.card === el/,
    'the toggle only acts while this card\'s editor is open');
  assert.match(bind[0], /toggleGainSign\(gainEditor\)/);
});

test('grid taps open the editor and paint() drops stale editor state', () => {
  const handler = between(phone, 'grid.onclick', 'document.addEventListener');
  assert.ok(handler.indexOf("closest('[data-gain]')") < handler.indexOf("closest('[data-action]')"));
  assert.match(handler, /openGainEditor\(cardEl,row\)/);
  const paint = between(phone, 'function paint()', '// All traffic is same-origin');
  assert.match(paint, /if \(!view\) \{ gainEditor = null;/);
  assert.match(paint, /if \(gainEditor\?\.card === grid\.children\[n\]\) gainEditor = null;/);
});
