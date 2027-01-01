// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { hitWire, segmentTouchesBounds } from '../apps/studio/canvas-marquee.mjs';
import { boundsIntersect, polylineIntersectsBounds } from '../third_party/comfyui/layoutMath.js';

// Reference oracle: the previous hitWire, copied verbatim in behaviour
// (Array.from materialises every sample before any segment is tested).
// It is intentionally not imported from the module under test.
function hitWireReference(path, box) {
  const bounds = path.getBBox();
  if (!boundsIntersect(bounds, box)) return false;
  const length = path.getTotalLength();
  const count = Math.max(2, Math.min(2048, Math.ceil(length / 3)));
  const points = Array.from({ length: count + 1 }, (_, i) => path.getPointAtLength(length * i / count));
  return polylineIntersectsBounds(points, box);
}

function fakePath({ bbox, length, pointAt }) {
  let calls = 0;
  const seen = [];
  const path = {
    getBBox: () => bbox,
    getTotalLength: () => length,
    getPointAtLength: t => { calls++; seen.push(t); return pointAt(t); }
  };
  return { path, calls: () => calls, seen };
}

const P = (x, y) => ({ x, y });

test('local segmentTouchesBounds matches third_party polylineIntersectsBounds([a, b], box)', () => {
  const box = { x: 0, y: 0, width: 10, height: 10 };
  const cases = [
    // [name, a, b, bounds, expected]
    ['inside', P(5, 5), P(8, 8), box, true],
    ['crossing horizontal', P(-5, 5), P(15, 5), box, true],
    ['crossing vertical', P(5, -5), P(5, 15), box, true],
    ['crossing diagonal corner to corner', P(-5, -5), P(15, 15), box, true],
    ['edge-touch top', P(-5, 0), P(15, 0), box, true],
    ['edge-touch bottom', P(-5, 10), P(15, 10), box, true],
    ['edge-touch left', P(0, -5), P(0, 15), box, true],
    ['edge-touch right', P(10, -5), P(10, 15), box, true],
    ['corner-touch endpoint at corner', P(-5, -5), P(0, 0), box, true],
    ['corner-touch through corner only', P(-5, 5), P(5, -5), box, true],
    ['outside parallel just above', P(-5, -1), P(15, -1), box, false],
    ['outside parallel just below', P(-5, 11), P(15, 11), box, false],
    ['outside left', P(-15, 5), P(-5, 5), box, false],
    ['outside right', P(15, 5), P(25, 5), box, false],
    ['outside diagonal short of corner', P(-5, -5), P(-1, -1), box, false],
    ['degenerate inside', P(5, 5), P(5, 5), box, true],
    ['degenerate on edge', P(0, 5), P(0, 5), box, true],
    ['degenerate on corner', P(10, 10), P(10, 10), box, true],
    ['degenerate outside', P(20, 5), P(20, 5), box, false],
    ['degenerate just above', P(5, -0.5), P(5, -0.5), box, false],
    ['reversed inside', P(8, 8), P(5, 5), box, true],
    ['reversed crossing', P(15, 5), P(-5, 5), box, true],
    ['reversed edge-touch', P(15, 0), P(-5, 0), box, true],
    ['reversed outside', P(15, -1), P(-5, -1), box, false],
    ['non-finite NaN first endpoint', P(NaN, 5), P(5, 5), box, false],
    ['non-finite Infinity first endpoint', P(-Infinity, 5), P(15, 5), box, false],
    ['non-finite Infinity second endpoint', P(5, 5), P(5, Infinity), box, false],
    ['non-finite -Infinity y', P(5, -Infinity), P(5, 5), box, false],
    ['negative coords inside', P(-8, -8), P(-2, -2), { x: -10, y: -10, width: 10, height: 10 }, true],
    ['negative coords crossing', P(-15, -5), P(5, -5), { x: -10, y: -10, width: 10, height: 10 }, true],
    ['negative coords edge-touch', P(-15, -10), P(5, -10), { x: -10, y: -10, width: 10, height: 10 }, true],
    ['negative coords outside', P(-15, -15), P(-5, -15), { x: -10, y: -10, width: 10, height: 10 }, false],
    ['zero-width box crossed', P(-5, 5), P(15, 5), { x: 5, y: 0, width: 0, height: 10 }, true],
    ['zero-height box crossed', P(5, -5), P(5, 15), { x: 0, y: 5, width: 10, height: 0 }, true],
    ['zero-area box at point', P(5, 5), P(5, 5), { x: 5, y: 5, width: 0, height: 0 }, true],
    ['zero-area box missed', P(5, 5), P(5, 5), { x: 6, y: 5, width: 0, height: 0 }, false],
    ['segment ending just inside corner', P(-5, -5), P(0.1, 0.1), box, true],
    ['segment ending just short of corner', P(-5, -5), P(-0.1, -0.1), box, false],
    ['starting inside ending outside', P(5, 5), P(20, 5), box, true],
  ];
  for (const [name, a, b, bounds, expected] of cases) {
    const local = segmentTouchesBounds(a, b, bounds);
    const reference = polylineIntersectsBounds([a, b], bounds);
    assert.equal(local, reference, `${name}: local=${local} reference=${reference}`);
    assert.equal(local, expected, `${name}: expected ${expected}, got ${local}`);
  }
});

test('streaming hitWire agrees with the Array.from oracle on synthetic paths', () => {
  const scenarios = [
    {
      name: 'straight line crossing',
      make: () => fakePath({ bbox: { x: 0, y: 0, width: 100, height: 100 }, length: 100, pointAt: t => P(t, 50) }),
      boxes: [
        [{ x: 40, y: 40, width: 20, height: 20 }, true],
        [{ x: 40, y: 0, width: 20, height: 10 }, false],
        [{ x: 120, y: 40, width: 20, height: 20 }, false],
        [{ x: 0, y: 50, width: 10, height: 0 }, true],
        [{ x: 99, y: 49, width: 1, height: 2 }, true],
      ],
    },
    {
      name: 'curve empty area (perimeter, interior box)',
      make: () => fakePath({
        bbox: { x: 0, y: 0, width: 100, height: 100 }, length: 400,
        pointAt: t => t <= 100 ? P(t, 0) : t <= 200 ? P(100, t - 100) : t <= 300 ? P(300 - t, 100) : P(0, 400 - t),
      }),
      boxes: [
        [{ x: 40, y: 40, width: 20, height: 20 }, false],
        [{ x: 40, y: -1, width: 20, height: 2 }, true],
        [{ x: 95, y: 95, width: 10, height: 10 }, true],
        [{ x: 120, y: 120, width: 10, height: 10 }, false],
        [{ x: 40, y: 0, width: 20, height: 1 }, true],
      ],
    },
    {
      name: 'curve crossing (sine)',
      make: () => fakePath({
        bbox: { x: 0, y: 0, width: 100, height: 100 }, length: 100,
        pointAt: t => P(t, 50 + 40 * Math.sin(t / 100 * Math.PI * 2)),
      }),
      boxes: [
        [{ x: 45, y: 45, width: 10, height: 10 }, true],
        [{ x: 20, y: 85, width: 10, height: 10 }, true],
        [{ x: 20, y: 40, width: 10, height: 10 }, false],
        [{ x: 120, y: 0, width: 10, height: 10 }, false],
      ],
    },
    {
      name: 'edge-touch',
      make: () => fakePath({ bbox: { x: 0, y: 0, width: 100, height: 20 }, length: 100, pointAt: t => P(t, 10) }),
      boxes: [
        [{ x: 40, y: 10, width: 20, height: 10 }, true],
        [{ x: 40, y: 0, width: 20, height: 10 }, true],
        [{ x: 40, y: 11, width: 20, height: 10 }, false],
        [{ x: 40, y: 9, width: 20, height: 1 }, true],
        [{ x: 0, y: 10, width: 1, height: 10 }, true],
      ],
    },
    {
      name: 'degenerate length 0 (count floor 2)',
      make: () => fakePath({ bbox: { x: 0, y: 0, width: 100, height: 100 }, length: 0, pointAt: () => P(50, 50) }),
      boxes: [
        [{ x: 40, y: 40, width: 20, height: 20 }, true],
        [{ x: 60, y: 60, width: 10, height: 10 }, false],
        [{ x: 50, y: 50, width: 0, height: 0 }, true],
      ],
    },
    {
      name: 'long wire (count capped at 2048)',
      make: () => fakePath({ bbox: { x: 0, y: 0, width: 10000, height: 20 }, length: 10000, pointAt: t => P(t, 0) }),
      boxes: [
        [{ x: 0, y: -1, width: 5, height: 2 }, true],
        [{ x: 4999, y: -1, width: 2, height: 2 }, true],
        [{ x: 9998, y: -1, width: 2, height: 2 }, true],
        [{ x: 100, y: 10, width: 100, height: 10 }, false],
        [{ x: 20000, y: 0, width: 10, height: 10 }, false],
      ],
    },
    {
      name: 'reversed path (samples in reverse)',
      make: () => fakePath({ bbox: { x: 0, y: 0, width: 100, height: 20 }, length: 100, pointAt: t => P(100 - t, 0) }),
      boxes: [
        [{ x: 0, y: -1, width: 10, height: 2 }, true],
        [{ x: 90, y: -1, width: 10, height: 2 }, true],
        [{ x: 40, y: 10, width: 10, height: 10 }, false],
        [{ x: 99, y: -1, width: 1, height: 2 }, true],
      ],
    },
    {
      name: 'bbox intersects but no sample segment touches (diagonal)',
      make: () => fakePath({
        bbox: { x: 0, y: 0, width: 100, height: 100 }, length: Math.SQRT2 * 100,
        pointAt: t => P(t / Math.SQRT2, t / Math.SQRT2),
      }),
      boxes: [
        [{ x: 0, y: 80, width: 20, height: 20 }, false],
        [{ x: 80, y: 0, width: 20, height: 20 }, false],
        [{ x: 40, y: 40, width: 20, height: 20 }, true],
        [{ x: 110, y: 110, width: 10, height: 10 }, false],
      ],
    },
  ];
  for (const scenario of scenarios) {
    for (const [box, expected] of scenario.boxes) {
      const fresh = scenario.make();
      const reference = scenario.make();
      const actual = hitWire(fresh.path, box);
      const oracle = hitWireReference(reference.path, box);
      assert.equal(actual, oracle, `${scenario.name} box=${JSON.stringify(box)}: streaming=${actual} oracle=${oracle}`);
      assert.equal(actual, expected, `${scenario.name} box=${JSON.stringify(box)}: expected ${expected}, got ${actual}`);
    }
  }
});

// Counting: length 90 -> count = ceil(90/3) = 30, samples at 0, 3, ..., 90
// (31 calls for a full scan). A hit on the segment ending at sample k
// (1-based segment k) needs samples 0..k, i.e. k + 1 calls, and must
// strictly beat the oracle's count + 1 calls. A miss must pay count + 1.
// These counts prove early stopping in call terms only; they do not
// directly measure heap allocation or GC. The "no retained point array"
// property rests on the implementation keeping only previous/current
// by construction, not on these counts.
test('hitWire stops sampling on the first touching segment', () => {
  const straight90 = () => fakePath({ bbox: { x: 0, y: 0, width: 90, height: 20 }, length: 90, pointAt: t => P(t, 0) });
  // [box, sample index k of the second endpoint of the first touching segment]
  const hits = [
    [{ x: 1, y: -1, width: 1, height: 2 }, 1],
    [{ x: 4, y: -1, width: 1, height: 2 }, 2],
    [{ x: 13, y: -1, width: 1, height: 2 }, 5],
  ];
  for (const [box, k] of hits) {
    const fresh = straight90();
    const reference = straight90();
    assert.equal(hitWire(fresh.path, box), true);
    assert.equal(hitWireReference(reference.path, box), true);
    assert.equal(fresh.calls(), k + 1, `hit ending at sample ${k}: expected ${k + 1} calls, got ${fresh.calls()}`);
    assert.equal(reference.calls(), 31, 'oracle must sample all count + 1 points');
    assert.ok(fresh.calls() < reference.calls(), 'streaming must call getPointAtLength strictly fewer times on a hit');
  }
  const miss = straight90();
  const missReference = straight90();
  assert.equal(hitWire(miss.path, { x: 10, y: 10, width: 10, height: 10 }), false);
  assert.equal(hitWireReference(missReference.path, { x: 10, y: 10, width: 10, height: 10 }), false);
  assert.equal(miss.calls(), 31, 'a miss must check every segment');
  assert.equal(missReference.calls(), 31);
  const outside = straight90();
  const outsideReference = straight90();
  assert.equal(hitWire(outside.path, { x: 200, y: 0, width: 10, height: 10 }), false);
  assert.equal(hitWireReference(outsideReference.path, { x: 200, y: 0, width: 10, height: 10 }), false);
  assert.equal(outside.calls(), 0, 'bbox fast path must not sample');
  assert.equal(outsideReference.calls(), 0);
});

test('hitWire keeps the exact sample sequence and the count floor / cap', () => {
  const straight90 = () => fakePath({ bbox: { x: 0, y: 0, width: 90, height: 20 }, length: 90, pointAt: t => P(t, 0) });
  const hit = straight90();
  const hitReference = straight90();
  assert.equal(hitWire(hit.path, { x: 13, y: -1, width: 1, height: 2 }), true);
  assert.equal(hitWireReference(hitReference.path, { x: 13, y: -1, width: 1, height: 2 }), true);
  assert.deepEqual(hit.seen, [0, 3, 6, 9, 12, 15]);
  assert.deepEqual(hitReference.seen, Array.from({ length: 31 }, (_, i) => 90 * i / 30));

  const miss = straight90();
  const missReference = straight90();
  assert.equal(hitWire(miss.path, { x: 10, y: 10, width: 10, height: 10 }), false);
  assert.equal(hitWireReference(missReference.path, { x: 10, y: 10, width: 10, height: 10 }), false);
  assert.deepEqual(miss.seen, missReference.seen, 'misses must sample the identical full sequence');

  // Count floor: length 0 -> count 2 -> 3 samples on a miss, 2 on a hit.
  const degenerate = () => fakePath({ bbox: { x: 0, y: 0, width: 100, height: 100 }, length: 0, pointAt: () => P(50, 50) });
  const dMiss = degenerate();
  assert.equal(hitWire(dMiss.path, { x: 60, y: 60, width: 10, height: 10 }), false);
  assert.equal(dMiss.calls(), 3);
  const dHit = degenerate();
  assert.equal(hitWire(dHit.path, { x: 40, y: 40, width: 20, height: 20 }), true);
  assert.equal(dHit.calls(), 2);

  // Count cap: length 10000 -> count 2048 -> 2049 samples on a miss.
  const long = () => fakePath({ bbox: { x: 0, y: 0, width: 10000, height: 20 }, length: 10000, pointAt: t => P(t, 0) });
  const lMiss = long();
  assert.equal(hitWire(lMiss.path, { x: 100, y: 10, width: 10, height: 10 }), false);
  assert.equal(lMiss.calls(), 2049);
  const lRef = long();
  assert.equal(hitWireReference(lRef.path, { x: 100, y: 10, width: 10, height: 10 }), false);
  assert.equal(lRef.calls(), 2049);
});
