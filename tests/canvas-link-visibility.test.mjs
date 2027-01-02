// SPDX-License-Identifier: AGPL-3.0-only
// Pure tests for the global link-visibility cycle: order, default,
// decision table (including per-scope precedence) and endpoint
// resolution. View state only — no DOM, no audio, no host traffic.
import assert from 'node:assert/strict';
import test from 'node:test';
import {
  DEFAULT_LINK_VISIBILITY, LINK_VISIBILITY_MODES, countHiddenWires,
  endpointIsHidden, hiddenWiresLabel, linkVisibilityLabel, nextLinkVisibilityMode,
  parseLinkVisibilityMode, shouldHideWire, wireEndpointHidden,
} from '../apps/studio/canvas-link-visibility.mjs';

test('cycle order is hideHidden -> showAll -> hideAll -> hideHidden', () => {
  assert.deepEqual(LINK_VISIBILITY_MODES, ['hideHidden', 'showAll', 'hideAll']);
  assert.equal(DEFAULT_LINK_VISIBILITY, 'hideHidden');
  assert.equal(nextLinkVisibilityMode('hideHidden'), 'showAll');
  assert.equal(nextLinkVisibilityMode('showAll'), 'hideAll');
  assert.equal(nextLinkVisibilityMode('hideAll'), 'hideHidden');
  // A full round trip returns to the start.
  let mode = 'hideHidden';
  for (let i = 0; i < 3; i++) mode = nextLinkVisibilityMode(mode);
  assert.equal(mode, 'hideHidden');
  for (let i = 0; i < 6; i++) mode = nextLinkVisibilityMode(mode);
  assert.equal(mode, 'hideHidden');
});

test('unknown values normalise to the default before advancing', () => {
  assert.equal(parseLinkVisibilityMode('hideHidden'), 'hideHidden');
  assert.equal(parseLinkVisibilityMode('showAll'), 'showAll');
  assert.equal(parseLinkVisibilityMode('hideAll'), 'hideAll');
  assert.equal(parseLinkVisibilityMode(undefined), 'hideHidden');
  assert.equal(parseLinkVisibilityMode(''), 'hideHidden');
  assert.equal(parseLinkVisibilityMode('Hide All'), 'hideHidden');
  assert.equal(parseLinkVisibilityMode(null), 'hideHidden');
  assert.equal(nextLinkVisibilityMode(undefined), 'showAll');
  assert.equal(nextLinkVisibilityMode('bogus'), 'showAll');
});

test('hideHidden hides only wires attached to a hidden endpoint', () => {
  assert.equal(shouldHideWire({ mode: 'hideHidden', endpointHidden: true }), true);
  assert.equal(shouldHideWire({ mode: 'hideHidden', endpointHidden: false }), false);
  assert.equal(shouldHideWire({ mode: 'hideHidden' }), false);
  assert.equal(shouldHideWire({ endpointHidden: true }), true);
});

test('showAll reveals hidden-endpoint wires; hideAll hides every wire', () => {
  assert.equal(shouldHideWire({ mode: 'showAll', endpointHidden: true }), false);
  assert.equal(shouldHideWire({ mode: 'showAll', endpointHidden: false }), false);
  assert.equal(shouldHideWire({ mode: 'hideAll', endpointHidden: true }), true);
  assert.equal(shouldHideWire({ mode: 'hideAll', endpointHidden: false }), true);
});

test('per-scope lines hide wins over every global mode', () => {
  for (const mode of LINK_VISIBILITY_MODES) {
    assert.equal(shouldHideWire({ mode, scopeHidden: true, endpointHidden: false }), true, mode);
    assert.equal(shouldHideWire({ mode, scopeHidden: true, endpointHidden: true }), true, mode);
  }
  // And the global mode still applies when no per-scope hide is set.
  assert.equal(shouldHideWire({ mode: 'showAll', scopeHidden: false, endpointHidden: true }), false);
});

test('endpointIsHidden reads muted, node bypass and rack bypass', () => {
  assert.equal(endpointIsHidden(null), false);
  assert.equal(endpointIsHidden(undefined), false);
  assert.equal(endpointIsHidden({}), false);
  assert.equal(endpointIsHidden({ muted: 'true' }), true);
  assert.equal(endpointIsHidden({ muted: 'false' }), false);
  assert.equal(endpointIsHidden({ bypass: 'true' }), true);
  assert.equal(endpointIsHidden({ bypassed: 'true' }), true);
  assert.equal(endpointIsHidden({ chainBypass: 'true' }), true);
  assert.equal(endpointIsHidden({ chainBypass: 'false', bypass: 'false', muted: 'false' }), false);
  assert.equal(endpointIsHidden({ muted: true }), true);
});

test('wireEndpointHidden resolves src through the feed card', () => {
  const cards = new Map([
    ['in1:A1/n1', { muted: 'false', bypass: 'false', chainBypass: 'false' }],
    ['in1:A1/n2', { muted: 'false', bypass: 'true', chainBypass: 'false' }],
    ['in1:A2/n9', { muted: 'true', bypass: 'false', chainBypass: 'false' }],
  ]);
  const lookup = key => cards.get(key) ?? null;
  assert.equal(wireEndpointHidden({ scope: 'in1:A1', from: 'n1', to: 'n2' }, lookup), true);
  assert.equal(wireEndpointHidden({ scope: 'in1:A1', from: 'n2', to: 'n1' }, lookup), true);
  assert.equal(wireEndpointHidden({ scope: 'in1:A1', from: 'n1', to: 'out' }, lookup), false);
  assert.equal(wireEndpointHidden({ scope: 'in1:A1', from: 'src', to: 'n1' }, lookup), false);
  assert.equal(wireEndpointHidden({ scope: 'in1:A1', from: 'src', to: 'n1', feed: { scope: 'in1:A2', from: 'n9' } }, lookup), true);
  assert.equal(wireEndpointHidden({ scope: 'in1:A1', from: 'src', to: 'n1', feed: { scope: 'in1:A1', from: 'n1' } }, lookup), false);
  assert.equal(wireEndpointHidden({ scope: 'in1:A1', from: 'n1', to: 'n2' }, null), false);
});

test('countHiddenWires counts the global hide set, once per wire', () => {
  const wires = [
    { endpointHidden: true }, { endpointHidden: true }, { endpointHidden: false }, { endpointHidden: false },
  ];
  assert.equal(countHiddenWires(wires, 'hideHidden'), 2);
  assert.equal(countHiddenWires(wires, 'hideAll'), 4);
  assert.equal(countHiddenWires(wires, 'showAll'), 0);
  assert.equal(countHiddenWires([], 'hideAll'), 0);
  assert.equal(countHiddenWires(wires, 'bogus'), 2, 'unknown mode normalises to hideHidden');
  assert.equal(countHiddenWires(null, 'hideAll'), 0);
  assert.equal(countHiddenWires(undefined, 'hideAll'), 0);
});

test('countHiddenWires: per-scope hide precedence does not double-count or inflate', () => {
  // Hidden by both a per-scope `lines` hide and the global mode: one wire.
  assert.equal(countHiddenWires([{ scopeHidden: true, endpointHidden: true }], 'hideHidden'), 1);
  assert.equal(countHiddenWires([{ scopeHidden: true, endpointHidden: true }], 'hideAll'), 1);
  // A scope-only hide is hidden by its scope, not by the global mode, so it
  // must not make the global indicator appear in hideHidden or showAll.
  assert.equal(countHiddenWires([{ scopeHidden: true, endpointHidden: false }], 'hideHidden'), 0);
  assert.equal(countHiddenWires([{ scopeHidden: true, endpointHidden: false }], 'showAll'), 0);
  assert.equal(countHiddenWires([{ scopeHidden: true, endpointHidden: false }], 'hideAll'), 1);
  // showAll counts 0 even when endpoints are hidden and scopes are hidden.
  assert.equal(countHiddenWires([
    { endpointHidden: true }, { scopeHidden: true, endpointHidden: true },
  ], 'showAll'), 0);
});

test('countHiddenWires resolves raw descriptors through endpointStates', () => {
  const cards = new Map([
    ['in1:A1/n1', { muted: 'false', bypass: 'false', chainBypass: 'false' }],
    ['in1:A1/n2', { muted: 'false', bypass: 'true', chainBypass: 'false' }],
    ['in1:A2/n9', { muted: 'true', bypass: 'false', chainBypass: 'false' }],
  ]);
  const wires = [
    { scope: 'in1:A1', from: 'src', to: 'n1' },
    { scope: 'in1:A1', from: 'n1', to: 'n2' },
    { scope: 'in1:A1', from: 'n2', to: 'out' },
    { scope: 'in1:A1', from: 'src', to: 'n1', feed: { scope: 'in1:A2', from: 'n9' } },
  ];
  assert.equal(countHiddenWires(wires, 'hideHidden', cards), 3);
  assert.equal(countHiddenWires(wires, 'hideAll', cards), 4);
  assert.equal(countHiddenWires(wires, 'showAll', cards), 0);
  // Plain-object endpointStates behave like the Map.
  const plain = Object.fromEntries(cards);
  assert.equal(countHiddenWires(wires, 'hideHidden', plain), 3);
  // A lookup function behaves like the Map, and no states means no endpoint hides.
  assert.equal(countHiddenWires(wires, 'hideHidden', key => cards.get(key) ?? null), 3);
  assert.equal(countHiddenWires(wires, 'hideHidden'), 0);
  assert.equal(countHiddenWires(wires, 'hideAll'), 4);
});

test('hiddenWiresLabel is bilingual and says hidden by view', () => {
  assert.equal(hiddenWiresLabel(0), '0 wires hidden by view');
  assert.equal(hiddenWiresLabel(1), '1 wire hidden by view');
  assert.equal(hiddenWiresLabel(3), '3 wires hidden by view');
  assert.equal(hiddenWiresLabel(1, true), '1 条连线因视图隐藏');
  assert.equal(hiddenWiresLabel(3, true), '3 条连线因视图隐藏');
});

test('labels are bilingual and mode-specific', () => {
  assert.equal(linkVisibilityLabel('hideHidden', false), 'Hide hidden-node links');
  assert.equal(linkVisibilityLabel('showAll', false), 'Show all links');
  assert.equal(linkVisibilityLabel('hideAll', false), 'Hide all links');
  assert.equal(linkVisibilityLabel('hideHidden', true), '隐藏隐藏节点连线');
  assert.equal(linkVisibilityLabel('showAll', true), '显示全部连线');
  assert.equal(linkVisibilityLabel('hideAll', true), '隐藏全部连线');
});
