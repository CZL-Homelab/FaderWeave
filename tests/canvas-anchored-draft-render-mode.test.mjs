// SPDX-License-Identifier: AGPL-3.0-only
// Anchored-draft preview follows the global link-render mode: the
// dashed preview is painted by the same wirePath geometry as the wires
// (spline / straight / linear), read live from the host getter on each
// render. Pure Node + DOM shim, synthetic data only. Cycling the mode
// through render() must not touch the draft store, its anchor, armed
// state, or cancellation.
// 锚定草稿预览跟随全局连线绘制模式：仅外观；切换模式不改草稿状态或锚点。
import assert from 'node:assert/strict';
import test from 'node:test';
import {
  createAnchoredDraftStore,
  mountAnchoredDraftLayer,
} from '../apps/studio/canvas-anchored-draft.mjs';
import { wirePath } from '../apps/studio/canvas-knots.mjs';
import { createDom } from './canvas-dom-shim.mjs';

const anchor = { scope: 'edge-1', id: 'n1', x: 120, y: 40 };
const free = { x: 320, y: 200 };

function mountWithMode(t, linkRenderMode) {
  const dom = createDom();
  t.after(dom.uninstall);
  const board = dom.doc.createElement('div');
  Object.assign(board.style, { left: '0px', top: '0px', width: '1000px', height: '640px' });
  board.className = 'board';
  dom.body.append(board);
  const store = createAnchoredDraftStore();
  const mounted = mountAnchoredDraftLayer(board, {
    store, zh: false, editable: () => true, linkRenderMode,
    anchor: (scope, id) => (scope === 'edge-1' && id === 'n1' ? { x: anchor.x, y: anchor.y } : null),
  });
  t.after(() => mounted.dispose());
  store.arm();
  store.begin(anchor, free);
  mounted.render();
  return { dom, board, store, mounted };
}

const previewD = board => board.querySelector('.fw-anchored-draft-preview')?.getAttribute('d');

test('draft preview follows the live linkRenderMode getter across all three modes', t => {
  let mode = 'spline';
  const { board, store, mounted } = mountWithMode(t, () => mode);

  assert.equal(previewD(board), wirePath(anchor, free, [], 'spline'));
  assert.match(previewD(board), /^M120,40 C/);

  mode = 'straight';
  mounted.render();
  assert.equal(previewD(board), wirePath(anchor, free, [], 'straight'));
  assert.equal(previewD(board), 'M120,40 L320,200');

  mode = 'linear';
  mounted.render();
  assert.equal(previewD(board), wirePath(anchor, free, [], 'linear'));
  // Orthogonal box route: horizontal, vertical at midpoint x=220, horizontal.
  assert.equal(previewD(board), 'M120,40 L220,40 L220,200 L320,200');

  mode = 'spline';
  mounted.render();
  assert.equal(previewD(board), wirePath(anchor, free, [], 'spline'));
});

test('mode switches leave the draft, its anchor and armed state untouched, and cancel still works', t => {
  let mode = 'straight';
  const { board, store, mounted } = mountWithMode(t, () => mode);
  const before = store.get('anchored-1');
  assert.equal(previewD(board), wirePath(anchor, free, [], 'straight'));

  mode = 'linear';
  mounted.render();
  mode = 'spline';
  mounted.render();
  assert.deepEqual(store.get('anchored-1'), before);
  assert.equal(store.count(), 1);
  assert.equal(mounted.armed(), true);
  const dot = board.querySelector('.fw-anchored-draft-anchor');
  assert.equal(dot.dataset.scope, 'edge-1');
  assert.equal(dot.dataset.from, 'n1');
  assert.match(dot.style.cssText, /left:120px;top:40px/);

  mounted.cancel();
  assert.equal(store.count(), 0);
  assert.equal(mounted.armed(), false);
  assert.equal(board.querySelector('.fw-anchored-draft-layer').hidden, true);
  assert.equal(board.querySelector('.fw-anchored-draft-preview'), null);
});

test('a plain-string mode and a missing option both stay compatible (default spline)', t => {
  const { board } = mountWithMode(t, 'linear');
  assert.equal(previewD(board), wirePath(anchor, free, [], 'linear'));

  const { board: plainBoard } = mountWithMode(t, undefined);
  assert.equal(previewD(plainBoard), wirePath(anchor, free, [], 'spline'));
  assert.match(previewD(plainBoard), /^M120,40 C/);
});
