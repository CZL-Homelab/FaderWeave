// SPDX-License-Identifier: AGPL-3.0-only
// Boundary: wirePath, wireSegment and insertKnot must see the same
// legal knot list (non-finite entries dropped, capped at
// MAX_POINTS - 2) in every render mode, so picking and knot handles
// index the points actually drawn. Pure Node, synthetic data only.
// 合并规范化边界：非法/超 cap 点不进入绘制、拾取或插入。
import assert from 'node:assert/strict';
import test from 'node:test';
import { MAX_POINTS, insertKnot, normalizeKnots, wirePath, wireSegment } from '../apps/studio/canvas-knots.mjs';

const a = { x: 0, y: 0 }, k1 = { x: 60, y: 40 }, k2 = { x: 140, y: 20 }, b = { x: 200, y: 100 };
// Interleaved illegal entries: null, NaN, Infinity, non-object.
const messy = [null, k1, { x: NaN, y: 1 }, { x: Infinity, y: 2 }, 'bad', k2, { x: 5, y: undefined }];

test('normalizeKnots keeps only finite points, in order, capped, by reference', () => {
  const out = normalizeKnots(messy);
  assert.deepEqual(out, [k1, k2]);
  assert.equal(out[0], k1);
  assert.equal(out[1], k2);
  assert.deepEqual(normalizeKnots(null), []);
  assert.deepEqual(normalizeKnots(undefined), []);
  assert.deepEqual(normalizeKnots('nope'), []);
  const many = Array.from({ length: 10 }, (_, i) => ({ x: i * 10, y: 0 }));
  assert.equal(normalizeKnots(many).length, MAX_POINTS - 2);
  assert.equal(normalizeKnots(many)[MAX_POINTS - 3], many[MAX_POINTS - 3]);
});

test('an already legal list keeps its array identity for wire captures and undo', () => {
  const legal = [k1, k2], empty = [];
  assert.equal(normalizeKnots(legal), legal);
  assert.equal(normalizeKnots(empty), empty);
  const messy = [null, k1, k2];
  assert.notEqual(normalizeKnots(messy), messy);
  const out = insertKnot(a, b, legal, { x: 30, y: 20 }, 'straight');
  assert.notEqual(out, legal);
  assert.deepEqual(legal, [k1, k2], 'insertKnot never mutates a legal input array');
});

test('wirePath and wireSegment agree on the normalized list in all three modes', () => {
  for (const mode of ['spline', 'straight', 'linear']) {
    assert.equal(wirePath(a, b, messy, mode), wirePath(a, b, [k1, k2], mode), mode);
    // Points on the first / second legal span pick that span, not the
    // raw (illegal-shifted) position.
    assert.equal(wireSegment(a, b, messy, { x: 30, y: 20 }, mode), 0, mode + ' first span');
    assert.equal(wireSegment(a, b, messy, { x: 100, y: 30 }, mode), 1, mode + ' second span');
    assert.equal(wireSegment(a, b, messy, { x: 170, y: 60 }, mode), 2, mode + ' last span');
  }
});

test('over-cap knots: only the first MAX_POINTS - 2 legal points are drawn or picked', () => {
  const knots = Array.from({ length: 10 }, (_, i) => ({ x: 50 * (i + 1), y: 0 }));
  for (const mode of ['spline', 'straight', 'linear']) {
    assert.equal(wirePath(a, { x: 700, y: 0 }, knots, mode), wirePath(a, { x: 700, y: 0 }, knots.slice(0, MAX_POINTS - 2), mode), mode);
  }
  // A point on the dropped 7th span (x=350) is on the last kept span.
  assert.equal(wireSegment(a, { x: 700, y: 0 }, knots, { x: 350, y: 0 }, 'straight'), MAX_POINTS - 2);
});

test('insertKnot filters illegal entries and inserts at the normalized position', () => {
  const out = insertKnot(a, b, messy, { x: 30, y: 20 }, 'straight');
  assert.deepEqual(out, [{ x: 30, y: 20 }, k1, k2]);
  // A full legal cable still refuses insertion but keeps legal points.
  const full = Array.from({ length: MAX_POINTS - 2 }, (_, i) => ({ x: 50 * (i + 1), y: 0 }));
  assert.deepEqual(insertKnot(a, { x: 700, y: 0 }, [null, ...full, { x: NaN, y: 0 }], { x: 10, y: 0 }), full);
  // Non-array knots are empty, not a throw.
  assert.deepEqual(insertKnot(a, b, null, { x: 30, y: 20 }), [{ x: 30, y: 20 }]);
});

test('legal input is unchanged: spline bytes, straight/linear strings, shared ids and tie order', () => {
  assert.equal(wirePath(a, b, [k1, k2]), 'M0,0 C46,0 14,40 60,40 C106,40 94,20 140,20 C186,20 154,100 200,100');
  assert.equal(wirePath(a, b, [k1, k2], 'straight'), 'M0,0 L60,40 L140,20 L200,100');
  assert.equal(wirePath(a, b, [k1, k2], 'linear'),
    'M0,0 L30,0 L30,40 L60,40 L100,40 L100,20 L140,20 L170,20 L170,100 L200,100');
  assert.equal(wireSegment(a, b, [k1, k2], { x: 30, y: 20 }), 0);
  // A shared anchor id survives normalization by reference.
  const shared = { x: 60, y: 40, shared: 7 };
  assert.equal(normalizeKnots([null, shared, { x: NaN, y: 0 }])[0], shared);
  assert.equal(insertKnot(a, b, [shared], { x: 30, y: 20 }, 'straight')[1], shared);
  // Coincident stroke at a vertex: the first tied span wins.
  assert.equal(wireSegment({ x: 0, y: 0 }, { x: 200, y: 0 }, [{ x: 100, y: 0 }], { x: 100, y: 0 }, 'straight'), 0);
});

test('wireSegment handles illegal knots safely instead of picking raw positions', () => {
  // Only one legal knot: spans are a->k1 and k1->b, never the NaN span.
  assert.equal(wireSegment(a, b, [null, k1, { x: NaN, y: 0 }], { x: 150, y: 70 }, 'straight'), 1);
  assert.equal(wireSegment(a, b, null, { x: 100, y: 50 }, 'straight'), 0);
  assert.equal(wireSegment(a, b, undefined, { x: 100, y: 50 }), 0);
});
