// SPDX-License-Identifier: AGPL-3.0-only
// Markup contract for deck/panel gain direct entry. No DOM: quickCards is a
// pure HTML-string function, so the editable gain entry is asserted as
// markup only. Commit/Escape/restore wiring in deck.mjs is exercised by the
// browser tests (agent 12); see the helper-detection test below.
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { quickCards } from '../apps/studio/panel-view.mjs';

const t = (_zh, en) => en;

function view(cards, rows) {
  return { panel: { cards, locked: false, editing: false, index: 0, flow: 'list' }, rows };
}

function row(id, gain, extra = {}) {
  return { id, tag: id.toUpperCase(), label: 'Channel ' + id, gain, input: true, mute: false, ...extra };
}

// Split rendered HTML into per-card <article> chunks and return the one
// matching id + field. Fails loudly if the card is missing, so a renamed
// card cannot silently pass.
function cardHtml(html, id, field) {
  const chunks = html.split('<article').slice(1).map(chunk => '<article' + chunk);
  const found = chunks.find(chunk => chunk.includes(`data-id="${id}"`) && chunk.includes(`data-field="${field}"`));
  assert.ok(found, `expected an article for ${id}/${field}`);
  return found;
}

function gainEntry(html, id) {
  const card = cardHtml(html, id, 'gain');
  const tags = [...card.matchAll(/<input\b[^>]*>/g)].map(match => match[0]);
  const entries = tags.filter(tag => tag.includes('data-gain-entry'));
  assert.equal(entries.length, 1, `editable gain card ${id} must have exactly one data-gain-entry input`);
  return entries[0];
}

function numericValue(tag) {
  const match = tag.match(/\bvalue="([^"]*)"/);
  assert.ok(match, 'gain entry input must carry a pre-filled value');
  return Number(match[1].replace(/[−–]/g, '-'));
}

test('editable gain card renders a text input pre-filled with the current dB value', () => {
  const html = quickCards(view([{ id: 'in1', field: 'gain', readOnly: false }], [row('in1', -6)]), t);
  const entry = gainEntry(html, 'in1');
  assert.match(entry, /type="text"/, 'gain entry must be a text input, not a range/number control');
  assert.equal(numericValue(entry), -6);
  assert.doesNotMatch(entry, /\bdisabled\b/, 'editable gain entry must not be disabled');
  // The entry belongs to the gain card, not leaked into neighbouring markup.
  assert.ok(cardHtml(html, 'in1', 'gain').includes(entry));
});

test('gain entry pre-fill tracks the row value across the [-60, 12] range', () => {
  for (const gain of [-60, -12.5, 0, 7.25, 12]) {
    const html = quickCards(view([{ id: 'in1', field: 'gain', readOnly: false }], [row('in1', gain)]), t);
    assert.equal(numericValue(gainEntry(html, 'in1')), gain, `gain ${gain}`);
  }
});

test('each editable gain card is pre-filled from its own row', () => {
  const html = quickCards(view(
    [{ id: 'in1', field: 'gain', readOnly: false }, { id: 'in2', field: 'gain', readOnly: false }],
    [row('in1', -3), row('in2', 4)]), t);
  assert.equal(numericValue(gainEntry(html, 'in1')), -3);
  assert.equal(numericValue(gainEntry(html, 'in2')), 4);
});

test('readOnly gain cards contain no editable input but still show the reading', () => {
  const html = quickCards(view([{ id: 'in1', field: 'gain', readOnly: true }], [row('in1', -6)]), t);
  const card = cardHtml(html, 'in1', 'gain');
  assert.doesNotMatch(card, /<input\b/, 'readOnly gain card must contain no input');
  assert.doesNotMatch(card, /data-gain-entry/, 'readOnly gain card must not carry a gain entry');
  assert.match(card, /<output>/, 'readOnly gain card must still render its reading');
});

test('readOnly gain cards do not gain an entry when another card is editable', () => {
  const html = quickCards(view(
    [{ id: 'in1', field: 'gain', readOnly: true }, { id: 'in2', field: 'gain', readOnly: false }],
    [row('in1', -6), row('in2', -6)]), t);
  assert.doesNotMatch(cardHtml(html, 'in1', 'gain'), /<input\b/);
  assert.equal(numericValue(gainEntry(html, 'in2')), -6);
});

test('deck.mjs gain parse/clamp helper, when exported, clamps to [-60, 12] and rejects NaN', async (t) => {
  // deck.mjs is a DOM module (top-level document/host wiring), so its
  // exports cannot be imported from Node without a fake DOM. Detect an
  // exported gain helper by source instead: if none exists, the markup
  // contract above is the whole Node-level surface and commit/Esc/clamp
  // behaviour is covered by the browser tests (agent 12).
  const source = readFileSync(fileURLToPath(new URL('../apps/studio/deck.mjs', import.meta.url)), 'utf8');
  const exported = [...source.matchAll(/export\s+(?:function|const|let|var)\s+([A-Za-z_$][\w$]*)/g)]
    .map(match => match[1])
    .filter(name => /gain|parse|clamp/i.test(name));
  if (!exported.length) {
    t.skip('deck.mjs exports no gain parse/clamp helper; markup contract only (wiring covered by browser tests)');
    return;
  }
  const deck = await import('../apps/studio/deck.mjs').catch(error => {
    t.skip(`deck.mjs exports ${exported.join(', ')} but cannot be imported without a DOM (${error.message}); wiring covered by browser tests`);
    return null;
  });
  if (!deck) return;
  const helper = exported.map(name => deck[name]).find(fn => typeof fn === 'function');
  assert.ok(helper, `expected an exported gain helper among ${exported.join(', ')}`);
  // A parse/clamp helper may return a number or {value}/{ok,value} style
  // result; normalise both so the contract, not the shape, is tested.
  const parse = raw => {
    const out = helper(raw);
    return typeof out === 'number' ? out : (out?.value ?? out?.gain ?? Number.NaN);
  };
  assert.equal(parse(20), 12, 'values above 12 clamp to 12');
  assert.equal(parse(-90), -60, 'values below -60 clamp to -60');
  assert.equal(parse(-6), -6, 'in-range values pass through');
  assert.ok(!Number.isFinite(parse('not-a-number')), 'unparsable input must be rejected, not coerced');
  assert.ok(!Number.isFinite(parse('')), 'empty input must be rejected');
});
