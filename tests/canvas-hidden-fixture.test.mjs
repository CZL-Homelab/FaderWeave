// SPDX-License-Identifier: AGPL-3.0-only
// Deterministic test of the browser fixture itself, not a substitute for
// the real Chrome line-visibility assertions in tests/desktop.
import test from 'node:test';
import assert from 'node:assert/strict';
import { hiddenCardFixture } from './desktop/canvas_hidden_fixture.mjs';

test('hidden-card fixture drives the native flag only for its target, through placement and remount', () => {
  class Card {
    constructor(key) { this.key = key; this.nativeHidden = false; }
    matches(selector) { return this.key === selector; }
    get hidden() { return this.nativeHidden; }
    set hidden(value) { this.nativeHidden = Boolean(value); }
  }
  const first = new Card('target');
  const other = new Card('other');
  const live = [first, other];
  const original = Object.getOwnPropertyDescriptor(Card.prototype, 'hidden');
  const previous = { HTMLElement: globalThis.HTMLElement, document: globalThis.document };
  globalThis.HTMLElement = Card;
  globalThis.document = { querySelectorAll: selector => live.filter(el => el.matches(selector)) };
  const selector = 'target';
  try {
    hiddenCardFixture({ selector, hidden: true });
    assert.equal(first.nativeHidden, true);
    assert.equal(first.hidden, true);
    assert.equal(other.hidden, false);
    // canvasBoard.place() recomputes a normally visible rack.
    first.hidden = false;
    assert.equal(first.nativeHidden, true);
    other.hidden = true;
    other.hidden = false;
    assert.equal(other.nativeHidden, false);
    // A remount uses a new element, not the old synthetic flag.
    const mounted = new Card('target');
    live[0] = mounted;
    assert.equal(mounted.nativeHidden, false);
    assert.equal(mounted.hidden, true);
    assert.equal(mounted.nativeHidden, true);
    mounted.hidden = false;
    assert.equal(mounted.nativeHidden, true);
    // Release restores the browser's original behavior and live flag.
    hiddenCardFixture({ selector, hidden: false });
    assert.deepEqual(Object.getOwnPropertyDescriptor(Card.prototype, 'hidden'), original);
    assert.equal(mounted.nativeHidden, false);
    mounted.hidden = true;
    mounted.hidden = false;
    assert.equal(mounted.hidden, false);
    assert.equal(globalThis.__fwCanvasHiddenFixture, undefined);
  } finally {
    hiddenCardFixture({ selector, hidden: false });
    for (const [key, value] of Object.entries(previous)) {
      if (value === undefined) delete globalThis[key]; else globalThis[key] = value;
    }
  }
});
