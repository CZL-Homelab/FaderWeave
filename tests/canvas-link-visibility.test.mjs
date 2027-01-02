// SPDX-License-Identifier: AGPL-3.0-only
// Pure tests for the global link-visibility cycle: order, default,
// decision table (including per-scope precedence) and endpoint
// resolution. View state only — no DOM, no audio, no host traffic.
import assert from 'node:assert/strict';
import test from 'node:test';
import {
  DEFAULT_LINK_VISIBILITY, LINK_VISIBILITY_MODES,
  endpointIsHidden, linkVisibilityLabel, nextLinkVisibilityMode,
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

test('labels are bilingual and mode-specific', () => {
  assert.equal(linkVisibilityLabel('hideHidden', false), 'Hide hidden-node links');
  assert.equal(linkVisibilityLabel('showAll', false), 'Show all links');
  assert.equal(linkVisibilityLabel('hideAll', false), 'Hide all links');
  assert.equal(linkVisibilityLabel('hideHidden', true), '隐藏隐藏节点连线');
  assert.equal(linkVisibilityLabel('showAll', true), '显示全部连线');
  assert.equal(linkVisibilityLabel('hideAll', true), '隐藏全部连线');
});
