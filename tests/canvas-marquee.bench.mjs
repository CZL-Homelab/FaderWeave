// SPDX-License-Identifier: AGPL-3.0-only
// Bounded scale bench for streaming hitWire vs the Array.from oracle.
// NOT a test: run directly with `node tests/canvas-marquee.bench.mjs`.
// It is guarded so `node --test` never executes it (NODE_TEST_CONTEXT is
// set by the test runner, and *.bench.mjs is not a default test pattern).
// Synthetic horizontal wires only; no DOM, no real devices.
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { hitWire } from '../apps/studio/canvas-marquee.mjs';
import { boundsIntersect, polylineIntersectsBounds } from '../third_party/comfyui/layoutMath.js';

function hitWireReference(path, box) {
  const bounds = path.getBBox();
  if (!boundsIntersect(bounds, box)) return false;
  const length = path.getTotalLength();
  const count = Math.max(2, Math.min(2048, Math.ceil(length / 3)));
  const points = Array.from({ length: count + 1 }, (_, i) => path.getPointAtLength(length * i / count));
  return polylineIntersectsBounds(points, box);
}

// Deterministic mixed set: every 3rd wire hits on the first segment,
// every next hits only on the last segment, the rest miss with a bbox
// that still overlaps the box. Length 9000 -> count capped at 2048.
function makeWires(n, counter) {
  const wires = [];
  for (let i = 0; i < n; i++) {
    const y = (i % 20) * 10;
    const wire = {
      path: {
        getBBox: () => ({ x: 0, y, width: 9000, height: 20 }),
        getTotalLength: () => 9000,
        getPointAtLength: t => { counter.calls++; return { x: t, y }; }
      }
    };
    if (i % 3 === 0) wire.box = { x: 1, y: y - 1, width: 1, height: 2 };
    else if (i % 3 === 1) wire.box = { x: 8998, y: y - 1, width: 2, height: 2 };
    else wire.box = { x: 100, y: y + 10, width: 10, height: 10 };
    wires.push(wire);
  }
  return wires;
}

function run(implementation, n) {
  const counter = { calls: 0 };
  const wires = makeWires(n, counter);
  const start = performance.now();
  const results = wires.map(({ path, box }) => implementation(path, box));
  const ms = performance.now() - start;
  return { calls: counter.calls, ms, results };
}

function main() {
  for (const n of [260, 1000]) {
    const fresh = run(hitWire, n);
    const reference = run(hitWireReference, n);
    if (JSON.stringify(fresh.results) !== JSON.stringify(reference.results)) {
      throw new Error(`bench results diverge at ${n} wires`);
    }
    const reduction = ((reference.calls - fresh.calls) / reference.calls * 100).toFixed(1);
    console.log(
      `canvas-marquee bench: wires=${n} newCalls=${fresh.calls} oldCalls=${reference.calls} ` +
      `reduction=${reduction}% newMs=${fresh.ms.toFixed(1)} oldMs=${reference.ms.toFixed(1)}`
    );
  }
}

if (!process.env.NODE_TEST_CONTEXT && process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  main();
}
