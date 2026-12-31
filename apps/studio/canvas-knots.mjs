// SPDX-License-Identifier: AGPL-3.0-only
// Draggable wire knots for the single-layer canvas. Pure geometry, no DOM.
// The curve follows the board spline from canvas-board.mjs: every segment is a
// cubic Bezier with horizontal handles whose length is max(46, |dx| * 0.46).

// A wire may hold at most this many points: both endpoints plus the knots.
export const MAX_POINTS = 8;

const isPoint = p => p !== null && typeof p === 'object'
  && Number.isFinite(p.x) && Number.isFinite(p.y);
const requirePoint = (p, name) => {
  if (!isPoint(p)) throw new TypeError(name + ' must be a finite {x,y} point');
};

// Distance from pt to the cubic the board spline draws between p and q: the
// same horizontal-handle Bezier wirePath paints, so hit selection and the
// rendered curve agree even where a segment folds back over itself. Coarse
// sampling plus one bounded ternary pass per segment: fixed work, no growth
// with the point count beyond the segments already there, and only the click
// path ever calls it. Zero-length spans stay valid single-point loops.
const SAMPLES = 64;
const REFINE = 24;
function curveDistance(p, q, pt) {
  const h = Math.max(46, Math.abs(q.x - p.x) * 0.46);
  const c1x = p.x + h, c2x = q.x - h;
  const dy = q.y - p.y;
  // Both handles carry their own endpoint's y, so y blends in closed form.
  const at = t => {
    const u = 1 - t;
    const w0 = u * u * u, w1 = 3 * u * u * t, w2 = 3 * u * t * t, w3 = t * t * t;
    const ex = pt.x - (w0 * p.x + w1 * c1x + w2 * c2x + w3 * q.x);
    const ey = pt.y - (p.y + (w2 + w3) * dy);
    return ex * ex + ey * ey;
  };
  let bestT = 0, best = at(0);
  for (let i = 1; i <= SAMPLES; i++) {
    const d = at(i / SAMPLES);
    if (d < best) { best = d; bestT = i / SAMPLES; }
  }
  // The closest point can sit anywhere in the winning coarse window; a
  // bounded ternary search narrows it, and the coarse best stays as a floor.
  let lo = Math.max(0, bestT - 1 / SAMPLES), hi = Math.min(1, bestT + 1 / SAMPLES);
  for (let i = 0; i < REFINE && hi - lo > 1e-9; i++) {
    const m1 = lo + (hi - lo) / 3, m2 = hi - (hi - lo) / 3;
    if (at(m1) < at(m2)) hi = m2; else lo = m1;
  }
  return Math.sqrt(Math.min(best, at((lo + hi) / 2)));
}

// Build the path d through a→knots→b with the board spline rule per segment.
// Non-finite knots are skipped; the point count is capped at MAX_POINTS.
export function wirePath(a, b, knots = []) {
  requirePoint(a, 'wirePath start');
  requirePoint(b, 'wirePath end');
  const used = (Array.isArray(knots) ? knots : []).filter(isPoint).slice(0, MAX_POINTS - 2);
  const pts = [a, ...used, b];
  let d = 'M' + pts[0].x + ',' + pts[0].y;
  for (let i = 0; i < pts.length - 1; i++) {
    const p = pts[i], q = pts[i + 1];
    const h = Math.max(46, Math.abs(q.x - p.x) * 0.46);
    d += ' C' + (p.x + h) + ',' + p.y + ' ' + (q.x - h) + ',' + q.y + ' ' + q.x + ',' + q.y;
  }
  return d;
}

// Insert point into the knot list on the segment whose DRAWN curve passes
// closest to it, so an Alt click on a folded or crossing cable lands in the
// interval under the pointer instead of the nearest straight chord. The
// pinned upstream (ComfyUI_frontend f139c90, resolvePointerTarget.ts) hit
// tests the rendered Bezier stroke and takes the first hit in path order;
// ties here keep the earliest segment as well. The polyline is a→knots→b,
// so segment i of it starts at knot index i; the new point lands right after
// that segment's start. Non-finite points and an already full list are
// ignored, and the input array is never mutated: a fresh list is always
// returned.
export function insertKnot(a, b, knots, point) {
  requirePoint(a, 'insertKnot start');
  requirePoint(b, 'insertKnot end');
  const list = Array.isArray(knots) ? knots.filter(isPoint).slice(0, MAX_POINTS - 2) : [];
  if (!isPoint(point) || list.length >= MAX_POINTS - 2) return list.slice();
  const poly = [a, ...list, b];
  let best = 0, bestDist = Infinity;
  for (let i = 0; i < poly.length - 1; i++) {
    const dist = curveDistance(poly[i], poly[i + 1], point);
    if (dist < bestDist) { bestDist = dist; best = i; }
  }
  return [...list.slice(0, best), point, ...list.slice(best)];
}
