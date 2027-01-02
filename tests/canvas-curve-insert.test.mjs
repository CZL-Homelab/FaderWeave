// SPDX-License-Identifier: AGPL-3.0-only
// Alt-click curve insertion on bent cables. A click must select the interval
// of the DRAWN cubic the pointer sits on, not the nearest straight chord:
// wirePath paints horizontal-handle Beziers (h = max(46, |dx| * 0.46)), and
// on folds or crossings the two metrics disagree. The pinned upstream
// (ComfyUI_frontend f139c90, resolvePointerTarget.ts / hitTesting.ts) hit
// tests the rendered Bezier stroke and takes the first hit in path order,
// then createReroute inserts after that segment. Pure Node, synthetic data,
// no DOM, no devices. 弯折线缆 Alt 点击插入：按真实三次曲线段选择区间。
import assert from 'node:assert/strict';
import test from 'node:test';
import * as knotsModule from '../apps/studio/canvas-knots.mjs';
import { MAX_POINTS, insertKnot, wirePath, wireSegment } from '../apps/studio/canvas-knots.mjs';

// ---- Independent oracle ----------------------------------------------------
// Dense sampler of the exact cubics wirePath emits. Written separately from
// the module so segment choice is checked against the geometry, not the
// implementation under test. Use a denser reference for long spans.
const handle = (p, q) => Math.max(46, Math.abs(q.x - p.x) * 0.46);
const cubicsOf = (a, knots, b) => {
  const pts = [a, ...knots, b];
  const list = [];
  for (let i = 0; i < pts.length - 1; i++) {
    const p = pts[i], q = pts[i + 1], h = handle(p, q);
    list.push({ p0: p, c1x: p.x + h, c2x: q.x - h, p1: q });
  }
  return list;
};
const onCurve = (cb, t) => {
  const u = 1 - t;
  return {
    x: u*u*u*cb.p0.x + 3*u*u*t*cb.c1x + 3*u*t*t*cb.c2x + t*t*t*cb.p1.x,
    y: cb.p0.y + (3*u*t*t + t*t*t) * (cb.p1.y - cb.p0.y), // y handles equal endpoint y
  };
};
const denseDistances = (a, knots, b, pt, steps = 2048) =>
  cubicsOf(a, knots, b).map(cb => {
    let best = Infinity;
    for (let s = 0; s <= steps; s++) {
      const q = onCurve(cb, s / steps);
      const d = Math.hypot(pt.x - q.x, pt.y - q.y);
      if (d < best) best = d;
    }
    return best;
  });
// Earliest segment wins exact ties, mirroring the module contract.
const oracleSegment = (a, knots, b, pt) => {
  const dists = denseDistances(a, knots, b, pt);
  let index = 0;
  for (let i = 1; i < dists.length; i++) {
    if (dists[i] < dists[index] - 1e-9) index = i;
  }
  return { index, dists };
};
const sortedDists = dists => [...dists].sort((x, y) => x - y);

// Deterministic PRNG so the battery is reproducible without dependencies.
const mulberry32 = seed => () => {
  seed |= 0; seed = seed + 0x6D2B79F5 | 0;
  let t = Math.imul(seed ^ seed >>> 15, 1 | seed);
  t = t + Math.imul(t ^ t >>> 7, 61 | t) ^ t;
  return ((t ^ t >>> 14) >>> 0) / 4294967296;
};

// Index of the interval a returned list selected: the fresh point sits at
// position k, i.e. right after segment k of a→knots→b started.
const chosenIndex = (out, point) => out.findIndex(p => p === point);

// ---- Shared hit testing and rendering --------------------------------------
test('insertion and branch selection share the bounded wire geometry API', () => {
  assert.deepEqual(Object.keys(knotsModule).sort(), ['MAX_POINTS', 'insertKnot', 'normalizeKnots', 'wirePath', 'wireSegment']);
  assert.equal(MAX_POINTS, 8);
});

test('wirePath rendering keeps the board-spline golden strings', () => {
  // Identical to the pre-fix output: the fix must not touch the paint path.
  assert.equal(wirePath({ x: 0, y: 0 }, { x: 90, y: 80 }, [{ x: 40, y: 30 }]),
    'M0,0 C46,0 -6,30 40,30 C86,30 44,80 90,80');
  const path = wirePath({ x: 0, y: 0 }, { x: 700, y: 0 },
    Array.from({ length: 10 }, (_, i) => ({ x: 50 * (i + 1), y: 0 })));
  assert.equal((path.match(/C/g) || []).length, MAX_POINTS - 1);
});

// ---- Reproduction: fold-back cables ----------------------------------------
// Verified against the dense oracle at 20k samples/segment: click (305,50)
// sits 0.30 px from segment 1's curve (it leaves knot (300,50) to the right)
// but 5.0 px from both chords that tie, so the chord rule inserted between
// the start and the first knot instead of between the two knots.
test('fold-back cable: a click on the outgoing lobe inserts between the knots', () => {
  const a = { x: 0, y: 0 }, k1 = { x: 300, y: 50 }, k2 = { x: 100, y: 300 }, b = { x: 420, y: 320 };
  const point = { x: 305, y: 50 };
  assert.equal(wireSegment(a, b, [k1, k2], point), 1);
  const out = insertKnot(a, b, [k1, k2], point);
  assert.deepEqual(out, [k1, point, k2]);
  assert.equal(chosenIndex(out, point), 1);
  const { index, dists } = oracleSegment(a, [k1, k2], b, point);
  assert.equal(index, 1);
  assert.ok(dists[1] < 0.31 && dists[0] > 4.9); // the click truly hugs segment 1
});

test('a shallow reverse span can pass under the pointer twice before the next knot', () => {
  const a = { x: 4400, y: 80 }, bend = { x: 335, y: 139 }, b = { x: 5000, y: 81 };
  const click = { x: 4501, y: 80 };
  const [first, second] = denseDistances(a, [bend], b, click, 131072);
  assert.ok(first < 0.1 && second > 2);
  assert.deepEqual(insertKnot(a, b, [bend], click), [click, bend]);
});

// Hairpin: the click (370,320) is 0.15 px from segment 1's curve near knot
// (380,330) while the chords measure 10.6 (seg 1) vs 10.3 (seg 2), so the
// chord rule appended after the last knot instead of inserting between them.
test('hairpin cable: a click on the return sweep inserts before the far knot', () => {
  const a = { x: 0, y: 0 }, k1 = { x: 400, y: 30 }, k2 = { x: 380, y: 330 }, b = { x: 40, y: 340 };
  const point = { x: 370, y: 320 };
  const out = insertKnot(a, b, [k1, k2], point);
  assert.deepEqual(out, [k1, point, k2]);
  const { index, dists } = oracleSegment(a, [k1, k2], b, point);
  assert.equal(index, 1);
  assert.ok(dists[1] < 0.16 && dists[2] > 11);
});

// ---- Crossings --------------------------------------------------------------
// Segments 0 and 2 of this wire cross at (283.97, 249.53). Near a crossing
// the chords can be far from the true curves: at (284,250) both curves pass
// within 0.26 px while chord 2 measures 9.9 px and chord 0 measures 17.8 px.
test('crossing cable: clicks pick the segment whose curve they sit on', () => {
  const a = { x: 0, y: 0 }, k1 = { x: 500, y: 400 }, k2 = { x: 100, y: 420 }, b = { x: 500, y: 20 };
  const near = { x: 284, y: 250 }; // segment 0 curve 0.24 px vs segment 2 curve 0.26 px
  const outNear = insertKnot(a, b, [k1, k2], near);
  assert.deepEqual(outNear, [near, k1, k2]);
  const left = { x: 278, y: 241 }; // 0.02 px onto segment 0's curve
  assert.deepEqual(insertKnot(a, b, [k1, k2], left), [left, k1, k2]);
  const right = { x: 287, y: 246 }; // segment 2 side: 0.97 px vs 4.52 px
  assert.deepEqual(insertKnot(a, b, [k1, k2], right), [k1, k2, right]);
  for (const point of [near, left, right]) {
    assert.equal(chosenIndex(insertKnot(a, b, [k1, k2], point), point),
      oracleSegment(a, [k1, k2], b, point).index);
  }
});

test('an exact tie still keeps the earliest segment', () => {
  // Symmetric wire: (100,100) is exactly 100 px from both curves.
  const point = { x: 100, y: 100 };
  assert.deepEqual(insertKnot({ x: 0, y: 0 }, { x: 200, y: 0 }, [{ x: 100, y: 0 }], point),
    [point, { x: 100, y: 0 }]);
  const a = { x: 4400, y: 80 }, b = { x: 5000, y: 80 }, bend = { x: 335, y: 80 };
  const overlap = { x: 4501, y: 80 };
  assert.deepEqual(insertKnot(a, b, [bend], overlap), [overlap, bend]);
});

// ---- Endpoints ---------------------------------------------------------------
test('clicks on endpoints and existing knots land in the first affected interval', () => {
  const a = { x: 20, y: 40 }, k1 = { x: 300, y: 90 }, k2 = { x: 340, y: 300 }, b = { x: 60, y: 320 };
  const knots = [k1, k2];
  // At the start: segment 0 distance 0, nothing else can beat it.
  assert.deepEqual(insertKnot(a, b, knots, { x: 20, y: 40 }), [{ x: 20, y: 40 }, k1, k2]);
  // At the end: only the last curve reaches distance 0.
  assert.deepEqual(insertKnot(a, b, knots, { x: 60, y: 320 }), [k1, k2, { x: 60, y: 320 }]);
  // On an existing knot: both neighbouring curves tie at 0, earliest wins,
  // so the new point takes the slot before that knot.
  assert.deepEqual(insertKnot(a, b, knots, { x: 300, y: 90 }), [{ x: 300, y: 90 }, k1, k2]);
});

// ---- Cap and invalid values ---------------------------------------------------
test('the point cap and invalid input keep the existing contract', () => {
  const a = { x: 0, y: 0 }, b = { x: 400, y: 0 };
  const full = Array.from({ length: MAX_POINTS - 2 }, (_, i) => ({ x: 100 * (i + 1), y: 0 }));
  const capped = insertKnot(a, b, full, { x: 350, y: 9 });
  assert.equal(wireSegment(a, b, full, { x: 350, y: 9 }), 3, 'a full cable can still branch');
  assert.deepEqual(capped, full);
  assert.notEqual(capped, full);
  // Over-long input is truncated to the cap first, then reported full.
  const over = Array.from({ length: 9 }, (_, i) => ({ x: 40 * (i + 1), y: 0 }));
  assert.deepEqual(insertKnot(a, b, over, { x: 100, y: 5 }), over.slice(0, MAX_POINTS - 2));
  // Five knots still accept one more point.
  const five = full.slice(0, 5);
  assert.equal(insertKnot(a, b, five, { x: 350, y: 9 }).length, MAX_POINTS - 2);
  // Invalid points are ignored with a fresh array.
  const one = [{ x: 10, y: 10 }];
  for (const bad of [{ x: NaN, y: 0 }, { x: 1 / 0, y: 0 }, { x: 1 }, null, undefined, 'x', {}]) {
    const out = insertKnot(a, b, one, bad);
    assert.deepEqual(out, one);
    assert.notEqual(out, one);
  }
  // Invalid knot lists behave like an empty list.
  for (const bad of [null, undefined, 'x', {}, 7]) {
    assert.deepEqual(insertKnot(a, b, bad, { x: 1, y: 2 }), [{ x: 1, y: 2 }]);
  }
  // Non-finite knots inside the list are skipped before selection.
  assert.deepEqual(
    insertKnot(a, b, [null, { x: NaN, y: 0 }, { x: 100, y: 0 }], { x: 250, y: 4 }),
    [{ x: 100, y: 0 }, { x: 250, y: 4 }]);
  // Endpoints stay required.
  assert.throws(() => insertKnot({ x: 0 }, { x: 1, y: 2 }, [], { x: 1, y: 1 }), TypeError);
  assert.throws(() => insertKnot(null, { x: 1, y: 2 }, [], { x: 1, y: 1 }), TypeError);
  assert.throws(() => insertKnot({ x: 0, y: 0 }, { x: 1 / 0, y: 2 }, [], { x: 1, y: 1 }), TypeError);
});

// ---- Purity -------------------------------------------------------------------
test('inputs are never mutated and every call returns a fresh array', () => {
  const a = Object.freeze({ x: 0, y: 0 });
  const b = Object.freeze({ x: 400, y: 0 });
  const k1 = Object.freeze({ x: 120, y: 60 });
  const point = Object.freeze({ x: 260, y: 90 });
  const knots = Object.freeze([k1]);
  const out = insertKnot(a, b, knots, point);
  assert.deepEqual(knots, [k1]);
  assert.deepEqual(out, [k1, point]);
  assert.notEqual(out, knots);
  // A coincident endpoint pair still yields one usable segment.
  assert.deepEqual(insertKnot({ x: 5, y: 5 }, { x: 5, y: 5 }, [], { x: 6, y: 6 }), [{ x: 6, y: 6 }]);
});

test('an inserted knot is carried by wirePath through the new point', () => {
  const a = { x: 0, y: 0 }, k1 = { x: 300, y: 50 }, k2 = { x: 100, y: 300 }, b = { x: 420, y: 320 };
  const point = { x: 305, y: 50 };
  const out = insertKnot(a, b, [k1, k2], point);
  const path = wirePath(a, b, out);
  assert.equal((path.match(/C/g) || []).length, out.length + 1);
  assert.ok(path.startsWith('M0,0'));
  assert.ok(path.includes('300,50') && path.includes('305,50') && path.includes('100,300'));
  assert.ok(path.endsWith('420,320'));
});

// ---- Oracle battery -------------------------------------------------------------
// Deterministic synthetic wires (including tight fold-backs) with clicks taken
// on the drawn curves, near knots and at endpoints. The chosen interval must
// match the dense oracle everywhere the two best segments differ by more than
// the 0.05 px ambiguity band; inside the band either interval is accepted.
test('segment choice matches a dense curve oracle across synthetic wires', () => {
  const rand = mulberry32(0xC0FFEE);
  let checked = 0, ambiguous = 0;
  for (let wire = 0; wire < 24; wire++) {
    const a = { x: Math.round(rand() * 80), y: 100 + Math.round(rand() * 200) };
    const knotCount = 1 + Math.floor(rand() * 4);
    const knots = [];
    let x = a.x + 80;
    for (let k = 0; k < knotCount; k++) {
      // Tight horizontal steps force fold-back curves; wide steps stay simple.
      x += (rand() < 0.5 ? 1 : -1) * (20 + Math.round(rand() * 260));
      knots.push({ x: Math.max(0, Math.min(700, x)), y: Math.round(rand() * 400) });
    }
    const b = { x: 500 + Math.round(rand() * 150), y: Math.round(rand() * 400) };
    const cbs = cubicsOf(a, knots, b);
    const clicks = [];
    for (let c = 0; c < 12; c++) {
      const s = Math.floor(rand() * cbs.length);
      const t = 0.08 + rand() * 0.84;
      const base = onCurve(cbs[s], t);
      // Offset along the normal so the click sits beside, not exactly on, the curve.
      const ahead = onCurve(cbs[s], Math.min(1, t + 0.01));
      const dx = ahead.x - base.x, dy = ahead.y - base.y;
      const len = Math.hypot(dx, dy) || 1;
      const off = (1 + rand() * 5) * (rand() < 0.5 ? -1 : 1);
      clicks.push({ x: Math.round(base.x - dy / len * off), y: Math.round(base.y + dx / len * off) });
    }
    clicks.push({ x: a.x, y: a.y }, { x: b.x, y: b.y });
    if (knots.length) clicks.push({ ...knots[0] });
    for (const point of clicks) {
      const out = insertKnot(a, b, knots, point);
      assert.equal(out.length, knots.length + 1);
      const chosen = chosenIndex(out, point);
      assert.notEqual(chosen, -1);
      const { index, dists } = oracleSegment(a, knots, b, point);
      const ordered = sortedDists(dists);
      if (ordered[1] - ordered[0] <= 0.05) {
        ambiguous++; // exact crossing or tie: either interval is within tolerance
      } else {
        assert.equal(chosen, index,
          `wire ${wire} click ${JSON.stringify(point)}: chosen ${chosen} vs curve-optimal ${index} (${dists.map(d => d.toFixed(3)).join(', ')})`);
      }
      checked++;
    }
  }
  assert.ok(checked >= 300, `battery coverage dropped to ${checked} clicks`);
  assert.ok(ambiguous >= 1, 'battery never exercised a tie or crossing');
});
