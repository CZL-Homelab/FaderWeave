// SPDX-License-Identifier: AGPL-3.0-only
// Global link (wire) visibility mode. View state only: cycling the mode
// repaints which `.fx-arc` groups carry `fx-lines-hidden` and never
// touches audio, mutes, bypass states, routes, permissions or scenes.
//
// ComfyUI_frontend f139c90, `src/composables/graph/linkVisibilityMode.ts`
// and `useCoreCommands.ts:443-462`: a three-state cycle
// hideHidden -> showAll -> hideAll -> hideHidden, default hideHidden.
// hideAll draws no links; showAll reveals links attached to hidden or
// bypassed nodes; hideHidden hides links attached to a hidden/bypassed
// node and keeps the rest. Studio has no upstream shortcut for the cycle,
// so the entry point is a visible toolbar button only.
//
// Precedence (defined once, here): a per-scope `lines` hide wins over
// every global mode, including showAll. The per-scope flag is the
// finer-grained hide; the global mode never re-shows a scope-hidden wire.
//
// Endpoints: a wire's endpoints are its `data-from` / `data-to` cards
// (the `src` pseudo-endpoint resolves through the wire's `data-feed`
// card, if any; `src`/`out` with no card are ordinary endpoints).
// A card counts as hidden only when it is actually hidden (the board's
// `hidden` flag, surfaced as `dataset.hidden` by the call sites).
// Bypassed and muted cards are NOT hidden: their signal still flows,
// so hiding their wires would misrepresent an active route as
// disconnected. This matches upstream hideHidden, which hides links
// of hidden nodes only.
export const LINK_VISIBILITY_MODES = ['hideHidden', 'showAll', 'hideAll'];
export const DEFAULT_LINK_VISIBILITY = 'hideHidden';

export function parseLinkVisibilityMode(value) {
  return LINK_VISIBILITY_MODES.includes(value) ? value : DEFAULT_LINK_VISIBILITY;
}

// One step along hideHidden -> showAll -> hideAll -> hideHidden.
// An unknown value first normalises to the default, then advances,
// so a corrupt stored preference lands on a known state.
export function nextLinkVisibilityMode(value) {
  const current = parseLinkVisibilityMode(value);
  return LINK_VISIBILITY_MODES[(LINK_VISIBILITY_MODES.indexOf(current) + 1) % LINK_VISIBILITY_MODES.length];
}

const truthy = value => value === true || value === 'true';

// Whether a card's dataset marks it hidden for link purposes.
export function endpointIsHidden(dataset) {
  if (!dataset || typeof dataset !== 'object') return false;
  return truthy(dataset.hidden);
}

// Decide whether one wire is hidden. `scopeHidden` is the per-scope
// `lines` flag on either endpoint (or the feed source); `endpointHidden`
// is whether either resolved endpoint card is actually hidden.
export function shouldHideWire({ mode = DEFAULT_LINK_VISIBILITY, scopeHidden = false, endpointHidden = false } = {}) {
  if (scopeHidden) return true;
  switch (parseLinkVisibilityMode(mode)) {
    case 'hideAll': return true;
    case 'showAll': return false;
    default: return !!endpointHidden; // hideHidden
  }
}

// Resolve a wire's endpoint cards through `lookup(key)`, which returns
// a dataset-like object for a card key (`scope/id`) or null. Returns
// true when either resolved endpoint card is hidden. `src`/`out` with
// no feed card are not hidden.
export function wireEndpointHidden(wire, lookup) {
  if (typeof lookup !== 'function') return false;
  const keyOf = (scope, id) => (id && id !== 'src' && id !== 'out') ? scope + '/' + id : null;
  const fromKey = wire?.from === 'src' && wire?.feed
    ? keyOf(wire.feed.scope, wire.feed.from)
    : keyOf(wire?.scope, wire?.from);
  const toKey = keyOf(wire?.scope, wire?.to);
  return Boolean((fromKey && endpointIsHidden(lookup(fromKey))) || (toKey && endpointIsHidden(lookup(toKey))));
}

export function linkVisibilityLabel(mode, zh = false) {
  switch (parseLinkVisibilityMode(mode)) {
    case 'showAll': return zh ? '显示全部连线' : 'Show all links';
    case 'hideAll': return zh ? '隐藏全部连线' : 'Hide all links';
    default: return zh ? '隐藏隐藏节点连线' : 'Hide hidden-node links';
  }
}

// How many wires the *global* mode hides, counted once per wire.
//
// `wires` is an iterable of wire descriptors: either pre-decided
// `{ endpointHidden, scopeHidden? }` entries, or raw
// `{ scope, from, to, feed? }` descriptors whose endpoint hiddenness
// is resolved through `endpointStates`. `endpointStates` may be a
// `Map` of card key (`scope/id`) to a dataset-like object, a plain
// object with the same shape, or a lookup function returning such
// an object (or null).
//
// The count is the global mode's own hide set, decided by
// `shouldHideWire` with the per-scope flag switched off. A per-scope
// `lines` hide therefore never inflates the global count and never
// makes the chip appear in `showAll` (where the global set is always
// empty); a wire hidden by both a scope hide and the global mode is
// still one wire and counts once, under its global condition. This
// keeps the indicator honest about view state only: it counts wires
// the global mode hides, not wires removed, muted or bypassed.
export function countHiddenWires(wires, mode, endpointStates) {
  if (!wires || typeof wires[Symbol.iterator] !== 'function') return 0;
  let lookup;
  if (typeof endpointStates === 'function') lookup = endpointStates;
  else if (endpointStates instanceof Map) lookup = key => endpointStates.get(key) ?? null;
  else if (endpointStates && typeof endpointStates === 'object')
    lookup = key => Object.prototype.hasOwnProperty.call(endpointStates, key) ? endpointStates[key] ?? null : null;
  else lookup = () => null;
  let count = 0;
  for (const wire of wires) {
    if (!wire || typeof wire !== 'object') continue;
    const endpointHidden = wire.endpointHidden !== undefined
      ? !!wire.endpointHidden
      : (wire.from !== undefined || wire.to !== undefined ? wireEndpointHidden(wire, lookup) : false);
    if (shouldHideWire({ mode, scopeHidden: false, endpointHidden })) count++;
  }
  return count;
}

// Bilingual chip text. The wording says hidden *by view*: the wires
// are still connected and still carry signal; only their drawing is
// suppressed by the global mode.
export function hiddenWiresLabel(count, zh = false) {
  const n = Number.isFinite(Number(count)) ? Math.max(0, Math.floor(Number(count))) : 0;
  if (zh) return n + ' 条连线因视图隐藏';
  return n + ' ' + (n === 1 ? 'wire' : 'wires') + ' hidden by view';
}

// Short name used in aria-labels / titles, without the "links" suffix
// already carried by the button text.
export function linkVisibilityName(mode, zh = false) {
  switch (parseLinkVisibilityMode(mode)) {
    case 'showAll': return zh ? '全部' : 'All';
    case 'hideAll': return zh ? '全部隐藏' : 'All hidden';
    default: return zh ? '隐藏隐藏节点' : 'Hide hidden nodes';
  }
}
