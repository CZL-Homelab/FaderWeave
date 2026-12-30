// SPDX-License-Identifier: AGPL-3.0-only
// Reproducible render-budget measurement for docs/canvas-verification.md.
// 可复现的渲染预算测量脚本：纯合成场景 + 最小 DOM 替身，无浏览器。
//
// Run:  node tests/canvas-render-budget.bench.mjs
// Reports operation counts (the deterministic metric) and shim wall time (a
// secondary signal; never a browser timing). Phases:
//   mount     building the board (element creation)
//   place1    the first, always-full wire placement
//   placeN    N renders whose geometry inputs did not change
//   drag      N pointer moves of one card, one move per animation frame
//   trigger   a flags/bends/locations change must still remeasure
import { createDom, fire } from './canvas-dom-shim.mjs';
import { buildScene, attachFrames } from './canvas-budget-scene.mjs';

const arg = name => {
  const hit = process.argv.find(item => item.startsWith('--' + name + '='));
  return hit ? Number(hit.split('=')[1]) : undefined;
};
const SIZES = arg('scenes') ? [arg('scenes')] : [4, 8, 16];
const RENDERS = arg('renders') ?? 10;
const MOVES = arg('moves') ?? 20;

const us = span => Number(span) / 1e3;
const row = (label, counts, span) => [label,
  'offsetReads=' + counts.offsetReads, 'rectReads=' + counts.rectReads,
  'dWrites=' + counts.dWrites, 'styleWrites=' + counts.styleWrites,
  'created=' + counts.created, 'us=' + us(span).toFixed(1)].join(' ');

for (const racks of SIZES) {
  const dom = createDom();
  let t0 = process.hrtime.bigint();
  const scene = buildScene(dom, { racks });
  const mount = { ...dom.count };
  const mountUs = us(process.hrtime.bigint() - t0);
  dom.resetCounts();
  t0 = process.hrtime.bigint();
  scene.place();
  const place1 = { ...dom.count };
  const place1Us = us(process.hrtime.bigint() - t0);
  dom.resetCounts();
  t0 = process.hrtime.bigint();
  for (let i = 0; i < RENDERS; i++) scene.place();
  const placeN = { ...dom.count };
  const placeNUs = us(process.hrtime.bigint() - t0) / RENDERS;
  // Drag one processor card with the real frames drag path.
  const { frames } = attachFrames(scene);
  const key = [...scene.view.cards.keys()].find(item => item.startsWith(scene.sends[0] + '/') &&
    scene.racks.get(scene.sends[0]).nodes.some(node => node.id === item.split('/')[1] && node.kind !== 'note'));
  const card = scene.view.cards.get(key);
  fire(scene.viewport, 'pointerdown', { target: card, clientX: 500, clientY: 400, pointerId: 7 });
  dom.resetCounts();
  t0 = process.hrtime.bigint();
  for (let i = 0; i < MOVES; i++) {
    fire(scene.viewport, 'pointermove', { target: card, clientX: 500 + 8 * (i + 1), clientY: 400 + 3 * (i + 1), pointerId: 7 });
    dom.pumpFrames();
  }
  const dragTotal = { ...dom.count };
  const dragUs = us(process.hrtime.bigint() - t0) / MOVES;
  fire(scene.viewport, 'pointerup', { target: card, clientX: 500 + 8 * MOVES, clientY: 400 + 3 * MOVES, pointerId: 7 });
  // A geometry trigger must still remeasure after all those skips.
  dom.resetCounts();
  scene.visual.toggle([key], 'lines');
  t0 = process.hrtime.bigint();
  scene.place();
  const trigger = { ...dom.count };
  const triggerUs = us(process.hrtime.bigint() - t0);
  const per = counts => Object.fromEntries(Object.entries(counts).map(([k, v]) => [k, +(v / MOVES).toFixed(2)]));
  console.log(`scene racks=${racks} cards=${scene.view.cards.size} wires=${scene.view.layer.querySelectorAll('.wire').length}`);
  console.log(' ' + row('mount  ', mount, mountUs));
  console.log(' ' + row('place1 ', place1, place1Us));
  console.log(' ' + row('placeN ', placeN, placeNUs) + `  (per render, N=${RENDERS})`);
  console.log(' ' + row('drag   ', per(dragTotal), dragUs) + `  (per move, N=${MOVES}; total dWrites=${dragTotal.dWrites})`);
  console.log(' ' + row('trigger', trigger, triggerUs) + `  (flags change -> remeasure ${trigger.offsetReads > 0 ? 'ok' : 'MISSING'})`);
  console.log(' drag recovered:', !frames.busy(), 'card at', card.style.left, card.style.top);
  dom.uninstall();
}
