// SPDX-License-Identifier: AGPL-3.0-only
// Link render modes: spline (default, byte-identical to the pre-change
// board spline), straight (one straight segment per point span) and
// linear (orthogonal box route per span: horizontal, vertical at the
// segment midpoint x, horizontal). Pure Node, synthetic data only.
// Picking (wireSegment / insertKnot) must agree with the rendered
// polyline for straight/linear, not with the Bezier curve.
// 连线绘制模式纯 Node 测试：仅合成数据，无 DOM、无设备。
import assert from 'node:assert/strict';
import test from 'node:test';
import * as knotsModule from '../apps/studio/canvas-knots.mjs';
import { MAX_POINTS, insertKnot, wirePath, wireSegment } from '../apps/studio/canvas-knots.mjs';

const a = { x: 0, y: 0 }, k1 = { x: 60, y: 40 }, k2 = { x: 140, y: 20 }, b = { x: 200, y: 100 };

test('the export surface is unchanged: mode is a parameter, not a new export', () => {
  assert.deepEqual(Object.keys(knotsModule).sort(), ['MAX_POINTS', 'insertKnot', 'normalizeKnots', 'wirePath', 'wireSegment']);
  assert.equal(MAX_POINTS, 8);
});

test('spline mode is byte-identical to the pre-change board spline', () => {
  const expected = 'M0,0 C46,0 14,40 60,40 C106,40 94,20 140,20 C186,20 154,100 200,100';
  assert.equal(wirePath(a, b, [k1, k2]), expected);
  assert.equal(wirePath(a, b, [k1, k2], 'spline'), expected);
  assert.equal(wirePath(a, b, [k1, k2], undefined), expected);
  assert.equal(wirePath({ x: 60, y: 80 }, { x: 320, y: 200 }),
    'M60,80 C' + (60 + Math.max(46, 260 * 0.46)) + ',80 ' + (320 - Math.max(46, 260 * 0.46)) + ',200 320,200');
});

test('unknown modes normalise to the spline', () => {
  assert.equal(wirePath(a, b, [k1, k2], 'bogus'), wirePath(a, b, [k1, k2]));
  assert.equal(wirePath(a, b, [k1, k2], 'STRAIGHT'), wirePath(a, b, [k1, k2]));
  assert.equal(wirePath(a, b, [k1, k2], 0), wirePath(a, b, [k1, k2]));
  assert.equal(wirePath(a, b, [k1, k2], null), wirePath(a, b, [k1, k2]));
});

test('straight renders one L per point span, through every knot', () => {
  assert.equal(wirePath(a, b, [k1, k2], 'straight'), 'M0,0 L60,40 L140,20 L200,100');
  assert.equal(wirePath(a, b, [], 'straight'), 'M0,0 L200,100');
  const d = wirePath(a, b, [k1, k2], 'straight');
  assert.ok(!d.includes('C') && (d.match(/ L/g) || []).length === 3);
});

test('linear renders an axis-aligned box route per span, through every knot', () => {
  // Segment midpoints: (0,0)->(60,40) turns at x=30, (60,40)->(140,20)
  // at x=100, (140,20)->(200,100) at x=170.
  assert.equal(wirePath(a, b, [k1, k2], 'linear'),
    'M0,0 L30,0 L30,40 L60,40 L100,40 L100,20 L140,20 L170,20 L170,100 L200,100');
  assert.equal(wirePath(a, b, [], 'linear'), 'M0,0 L100,0 L100,100 L200,100');
  const points = wirePath(a, b, [k1, k2], 'linear').match(/-?\d+(?:\.\d+)?,-?\d+(?:\.\d+)?/g).map(s => s.split(',').map(Number));
  for (let i = 0; i < points.length - 1; i++) {
    assert.ok(points[i][0] === points[i + 1][0] || points[i][1] === points[i + 1][1],
      `linear leg ${i} is axis-aligned: ${points[i]} -> ${points[i + 1]}`);
  }
});

test('linear collapses degenerate legs instead of emitting zero-length segments', () => {
  assert.equal(wirePath({ x: 0, y: 0 }, { x: 0, y: 50 }, [], 'linear'), 'M0,0 L0,50');
  assert.equal(wirePath({ x: 0, y: 10 }, { x: 100, y: 10 }, [], 'linear'), 'M0,10 L50,10 L100,10');
  assert.equal(wirePath({ x: 5, y: 5 }, { x: 5, y: 5 }, [], 'linear'), 'M5,5');
  assert.equal(wirePath({ x: 5, y: 5 }, { x: 5, y: 5 }, [], 'straight'), 'M5,5');
  // A reversed span still routes horizontally, then vertically, then horizontally.
  assert.equal(wirePath({ x: 200, y: 0 }, { x: 40, y: 90 }, [], 'linear'),
    'M200,0 L120,0 L120,90 L40,90');
});

test('straight and linear keep the MAX_POINTS cap and finite-knot filtering', () => {
  const knots = Array.from({ length: 10 }, (_, i) => ({ x: 50 * (i + 1), y: 0 }));
  const straight = wirePath({ x: 0, y: 0 }, { x: 700, y: 0 }, knots, 'straight');
  assert.equal((straight.match(/ L/g) || []).length, MAX_POINTS - 1);
  assert.ok(straight.includes('300,0') && !straight.includes('350,0') && straight.endsWith('700,0'));
  const linear = wirePath({ x: 0, y: 0 }, { x: 700, y: 0 }, knots, 'linear');
  // Every span is horizontal, so each contributes its midpoint leg only.
  assert.equal((linear.match(/ L/g) || []).length, 2 * (MAX_POINTS - 1));
  assert.ok(!linear.includes('350,0') && linear.endsWith('700,0'));
  assert.throws(() => wirePath({ x: 0, y: 0 }, { x: 1 / 0, y: 2 }, [], 'straight'), TypeError);
  assert.equal(
    wirePath(a, b, [null, { x: NaN, y: 0 }, k1, { x: 1 / 0, y: 2 }], 'straight'),
    'M0,0 L60,40 L200,100');
  assert.equal(
    wirePath(a, b, [null, { x: NaN, y: 0 }, k1, { x: 1 / 0, y: 2 }], 'linear'),
    'M0,0 L30,0 L30,40 L60,40 L130,40 L130,100 L200,100');
});

// Independent oracles for the rendered polylines: straight is the point
// list itself, linear inserts a midpoint-x elbow pair per span.
const straightPolyline = (a, knots, b) => [a, ...knots, b];
const linearPolyline = (a, knots, b) => {
  const pts = [a, ...knots, b], out = [pts[0]];
  for (let i = 0; i < pts.length - 1; i++) {
    const mid = (pts[i].x + pts[i + 1].x) / 2;
    out.push({ x: mid, y: pts[i].y }, { x: mid, y: pts[i + 1].y }, pts[i + 1]);
  }
  return out;
};
const legMidpoints = (poly, segment) => {
  // Legs belonging to span `segment`: count spans by their endpoints.
  const pts = [a, ...[k1, k2], b];
  let start = 0, end = 0;
  for (let s = 0; s < segment; s++) {
    const span = poly.slice(start, poly.indexOf(pts[s + 1]) + 1);
    end = poly.indexOf(pts[s + 1]);
    start = end;
  }
  const span = poly.slice(start, poly.indexOf(pts[segment + 1]) + 1);
  return span.slice(1).map((p, i) => ({ x: (span[i].x + p.x) / 2, y: (span[i].y + p.y) / 2 }));
};

test('wireSegment picks the span whose rendered straight segment a point sits on', () => {
  assert.equal(wireSegment(a, b, [k1, k2], { x: 30, y: 20 }, 'straight'), 0);
  assert.equal(wireSegment(a, b, [k1, k2], { x: 100, y: 30 }, 'straight'), 1);
  assert.equal(wireSegment(a, b, [k1, k2], { x: 170, y: 60 }, 'straight'), 2);
  // Every midpoint of the drawn straight polyline is picked as its span.
  for (let s = 0; s < 3; s++) {
    for (const pt of legMidpoints(straightPolyline(a, [k1, k2], b), s)) {
      assert.equal(wireSegment(a, b, [k1, k2], pt, 'straight'), s, `straight span ${s} at ${JSON.stringify(pt)}`);
    }
  }
});

test('wireSegment picks the span whose rendered linear legs a point sits on', () => {
  // Horizontal legs: span 0 at y=0 (x<30) and y=40 (30<x<60),
  // span 1 at y=40 (60<x<100) and y=20 (100<x<140), span 2 at y=20, y=100.
  assert.equal(wireSegment(a, b, [k1, k2], { x: 15, y: 0 }, 'linear'), 0);
  assert.equal(wireSegment(a, b, [k1, k2], { x: 80, y: 40 }, 'linear'), 1);
  assert.equal(wireSegment(a, b, [k1, k2], { x: 155, y: 20 }, 'linear'), 2);
  // Vertical legs: x=30 (span 0), x=100 (span 1), x=170 (span 2).
  assert.equal(wireSegment(a, b, [k1, k2], { x: 30, y: 20 }, 'linear'), 0);
  assert.equal(wireSegment(a, b, [k1, k2], { x: 100, y: 30 }, 'linear'), 1);
  assert.equal(wireSegment(a, b, [k1, k2], { x: 170, y: 60 }, 'linear'), 2);
  // Every midpoint of the drawn linear polyline is picked as its span.
  for (let s = 0; s < 3; s++) {
    for (const pt of legMidpoints(linearPolyline(a, [k1, k2], b), s)) {
      assert.equal(wireSegment(a, b, [k1, k2], pt, 'linear'), s, `linear span ${s} at ${JSON.stringify(pt)}`);
    }
  }
  // A point on the straight diagonal but off the linear route still
  // resolves to the same span when that span is the nearest drawn leg.
  assert.equal(wireSegment(a, b, [k1, k2], { x: 100, y: 30 }, 'linear'), 1);
});

test('wireSegment without a mode keeps the spline curve distance', () => {
  const kA = { x: 300, y: 50 }, kB = { x: 100, y: 300 };
  assert.equal(wireSegment({ x: 0, y: 0 }, { x: 420, y: 320 }, [kA, kB], { x: 305, y: 50 }), 1);
  assert.equal(wireSegment({ x: 0, y: 0 }, { x: 420, y: 320 }, [kA, kB], { x: 305, y: 50 }, 'spline'), 1);
  assert.equal(wireSegment({ x: 0, y: 0 }, { x: 420, y: 320 }, [kA, kB], { x: 305, y: 50 }, 'bogus'), 1);
});

test('insertKnot uses the rendered geometry of the given mode', () => {
  const onLinearLeg = { x: 100, y: 30 }; // vertical leg of span 1
  assert.deepEqual(insertKnot(a, b, [k1, k2], onLinearLeg, 'linear'), [k1, onLinearLeg, k2]);
  const onStraight = { x: 100, y: 30 }; // on the straight segment too
  assert.deepEqual(insertKnot(a, b, [k1, k2], onStraight, 'straight'), [k1, onStraight, k2]);
  const firstLeg = { x: 15, y: 0 }; // horizontal leg of span 0 in linear
  assert.deepEqual(insertKnot(a, b, [k1, k2], firstLeg, 'linear'), [firstLeg, k1, k2]);
  // The default remains the spline insertion, and the list is not mutated.
  const knots = [k1, k2];
  insertKnot(a, b, knots, onLinearLeg, 'linear');
  assert.deepEqual(knots, [k1, k2]);
});

test('an inserted knot is carried by wirePath in every mode', () => {
  const point = { x: 100, y: 30 };
  const knots = insertKnot(a, b, [k1, k2], point, 'linear');
  assert.ok(wirePath(a, b, knots).includes('100,30'));
  assert.ok(wirePath(a, b, knots, 'straight').includes(' L100,30'));
  assert.ok(wirePath(a, b, knots, 'linear').includes(' L100,30'));
});
