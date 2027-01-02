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
// A card counts as hidden when its DOM state says muted, node-bypassed
// (`dataset.bypass`) or rack-bypassed (`dataset.chainBypass`). The
// task's `dataset.bypassed` spelling is also accepted, so the decision
// does not depend on which name a host sets.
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
  return truthy(dataset.muted) || truthy(dataset.bypass) ||
    truthy(dataset.bypassed) || truthy(dataset.chainBypass);
}

// Decide whether one wire is hidden. `scopeHidden` is the per-scope
// `lines` flag on either endpoint (or the feed source); `endpointHidden`
// is whether either resolved endpoint card is muted/bypassed.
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

// Short name used in aria-labels / titles, without the "links" suffix
// already carried by the button text.
export function linkVisibilityName(mode, zh = false) {
  switch (parseLinkVisibilityMode(mode)) {
    case 'showAll': return zh ? '全部' : 'All';
    case 'hideAll': return zh ? '全部隐藏' : 'All hidden';
    default: return zh ? '隐藏隐藏节点' : 'Hide hidden nodes';
  }
}
