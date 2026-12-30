// SPDX-License-Identifier: AGPL-3.0-only
// Pure Node tests for the draggable wire knots. No DOM, no devices, synthetic data only.
// 转接点纯 Node 测试：无 DOM、无设备，仅合成数据。
import assert from 'node:assert/strict';
import test from 'node:test';
import { MAX_POINTS, insertKnot, wirePath } from '../apps/studio/canvas-knots.mjs';

// Mirror of the board spline rule, used to build expectations.
// 复刻原 spline 规则，用于构造期望值。
const handle = (p, q) => Math.max(46, Math.abs(q.x - p.x) * 0.46);
const expectedPath = pts => {
  let d = 'M' + pts[0].x + ',' + pts[0].y;
  for (let i = 0; i < pts.length - 1; i++) {
    const p = pts[i], q = pts[i + 1], h = handle(p, q);
    d += ' C' + (p.x + h) + ',' + p.y + ' ' + (q.x - h) + ',' + q.y + ' ' + q.x + ',' + q.y;
  }
  return d;
};

test('module exposes the eight point cap', () => {
  assert.equal(MAX_POINTS, 8);
});

test('wirePath with no knots matches the board spline', () => {
  const a = { x: 60, y: 80 }, b = { x: 320, y: 200 };
  assert.equal(wirePath(a, b), expectedPath([a, b]));
  assert.equal(wirePath(a, b), 'M60,80 C' + (60 + handle(a, b)) + ',80 ' + (320 - handle(a, b)) + ',200 320,200');
});

test('wirePath passes through every knot with the board handle rule', () => {
  const a = { x: 0, y: 0 }, k1 = { x: 40, y: 30 }, b = { x: 90, y: 80 };
  // Golden string with hand-computed handles (every dx keeps the 46 floor).
  assert.equal(wirePath(a, b, [k1]), 'M0,0 C46,0 -6,30 40,30 C86,30 44,80 90,80');
  const two = { x: 100, y: 60 };
  assert.equal(wirePath(a, b, [k1, two]), expectedPath([a, k1, two, b]));
  assert.equal((wirePath(a, b, [k1, two]).match(/C/g) || []).length, 3);
});

test('wirePath caps the path at eight points', () => {
  const knots = Array.from({ length: 10 }, (_, i) => ({ x: 50 * (i + 1), y: 0 }));
  const path = wirePath({ x: 0, y: 0 }, { x: 700, y: 0 }, knots);
  assert.equal((path.match(/C/g) || []).length, MAX_POINTS - 1);
  assert.ok(path.includes('300,0')); // sixth knot is kept
  assert.ok(!path.includes('350,0')); // seventh knot is dropped
  assert.ok(path.endsWith('700,0'));
});

test('wirePath skips non-finite knots but requires finite endpoints', () => {
  const a = { x: 0, y: 0 }, k = { x: 40, y: 30 }, b = { x: 90, y: 80 };
  assert.equal(wirePath(a, b, [null, undefined, 'x', { x: NaN, y: 0 }, k, { x: 1 / 0, y: 2 }]),
    expectedPath([a, k, b]));
  assert.throws(() => wirePath({ x: 0, y: 0 }, { x: 1 / 0, y: 2 }), TypeError);
  assert.throws(() => wirePath(null, { x: 1, y: 2 }), TypeError);
  assert.throws(() => wirePath({ x: 1 }, { x: 1, y: 2 }), TypeError);
});

test('insertKnot adds the point to the only segment and never mutates the list', () => {
  const a = { x: 0, y: 0 }, b = { x: 400, y: 0 }, point = { x: 200, y: 80 };
  const empty = [];
  const out = insertKnot(a, b, empty, point);
  assert.deepEqual(out, [point]);
  assert.deepEqual(empty, []); // input untouched
  assert.notEqual(out, empty);
  const knots = [{ x: 10, y: 10 }];
  const grown = insertKnot(a, b, knots, point);
  assert.deepEqual(knots, [{ x: 10, y: 10 }]); // input untouched
  assert.notEqual(grown, knots);
  assert.equal(grown.length, 2);
});

test('insertKnot picks the segment nearest the point', () => {
  const a = { x: 0, y: 0 }, b = { x: 400, y: 0 };
  const knots = [{ x: 100, y: 0 }, { x: 200, y: 0 }, { x: 300, y: 0 }];
  const out = insertKnot(a, b, knots, { x: 250, y: 5 });
  assert.deepEqual(out, [{ x: 100, y: 0 }, { x: 200, y: 0 }, { x: 250, y: 5 }, { x: 300, y: 0 }]);
  // First segment nearest: the point lands before the first knot.
  assert.deepEqual(insertKnot(a, b, knots, { x: 10, y: 4 }), [{ x: 10, y: 4 }, ...knots]);
  // Last segment nearest: the point lands after the last knot.
  assert.deepEqual(insertKnot(a, b, knots, { x: 390, y: 4 }), [...knots, { x: 390, y: 4 }]);
});

test('insertKnot keeps the earliest segment on a tie', () => {
  const knots = [{ x: 100, y: 0 }];
  const point = { x: 100, y: 100 }; // 100 away from both segments
  assert.deepEqual(insertKnot({ x: 0, y: 0 }, { x: 200, y: 0 }, knots, point), [point, ...knots]);
});

test('insertKnot ignores non-finite points and a full list, returning a fresh array', () => {
  const a = { x: 0, y: 0 }, b = { x: 400, y: 0 }, knots = [{ x: 10, y: 10 }];
  for (const bad of [{ x: NaN, y: 0 }, { x: 1 / 0, y: 0 }, { x: 1 }, null, undefined, 'x', {}]) {
    const out = insertKnot(a, b, knots, bad);
    assert.deepEqual(out, knots);
    assert.notEqual(out, knots);
  }
  const full = Array.from({ length: MAX_POINTS - 2 }, (_, i) => ({ x: 100 * (i + 1), y: 0 }));
  const capped = insertKnot(a, b, full, { x: 350, y: 9 });
  assert.deepEqual(capped, full);
  assert.notEqual(capped, full);
});

test('insertKnot tolerates coincident endpoints', () => {
  assert.deepEqual(insertKnot({ x: 5, y: 5 }, { x: 5, y: 5 }, [], { x: 6, y: 6 }), [{ x: 6, y: 6 }]);
});

test('an inserted knot is carried by wirePath through the new point', () => {
  const a = { x: 0, y: 0 }, b = { x: 400, y: 0 }, point = { x: 200, y: 80 };
  const knots = insertKnot(a, b, [], point);
  const path = wirePath(a, b, knots);
  assert.equal(path, 'M0,0 C92,0 108,80 200,80 C292,80 308,0 400,0');
  assert.ok(path.includes('200,80'));
});