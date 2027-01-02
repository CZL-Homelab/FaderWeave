// SPDX-License-Identifier: AGPL-3.0-only
// Browser-only synthetic input for the hidden-node wire cases. The real board
// owns HTMLElement.hidden and recomputes it from the visible rack paths on
// each place(); a naked one-time DOM assignment is therefore not stable when
// the toolbar wraps, a chip appears, or the language remounts the canvas.
// There is no per-effect hide command in the fixture's three-card send.
// Keep the *one selected synthetic card* hidden using the native property
// (including its real attribute/CSS effects) until the test releases it.
// All other nodes retain the native behavior. This does not test production
// persistence of a manually hidden node, nor alter routing or redraw code.
export function hiddenCardFixture({ selector, hidden }) {
  const key = '__fwCanvasHiddenFixture';
  const proto = HTMLElement.prototype;
  const installed = globalThis[key];
  if (!hidden) {
    if (!installed) return;
    if (installed.selector !== selector) throw new Error('wrong hidden-card fixture');
    Object.defineProperty(proto, 'hidden', installed.native);
    delete globalThis[key];
    for (const el of document.querySelectorAll(selector)) installed.native.set.call(el, false);
    return;
  }
  if (installed) {
    if (installed.selector !== selector) throw new Error('only one synthetic hidden card is supported');
    return;
  }
  const native = Object.getOwnPropertyDescriptor(proto, 'hidden');
  if (typeof native?.get !== 'function' || typeof native?.set !== 'function' || !native.configurable)
    throw new Error('native hidden property unavailable');
  const matches = el => el.matches(selector);
  Object.defineProperty(proto, 'hidden', {
    ...native,
    get() {
      if (matches(this) && native.get.call(this) !== true) native.set.call(this, true);
      return native.get.call(this);
    },
    set(value) {
      native.set.call(this, matches(this) ? true : value);
    },
  });
  globalThis[key] = { selector, native };
  for (const el of document.querySelectorAll(selector)) native.set.call(el, true);
}
