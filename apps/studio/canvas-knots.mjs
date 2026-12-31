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

const handleLength = (p, q) => Math.max(46, Math.abs(q.x - p.x) * 0.46);

// Only Alt-click needs this bounded search. A reversed span can pass the
// pointer twice, so refine each local minimum on each side of a fold.
const SAMPLES = 64;
const REFINE = 40;
function curveDistance(p, q, pt) {
  const h = handleLength(p, q), dx = q.x - p.x;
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
  let best = Math.min(at(0), at(1));
  const scan = (start, end) => {
    const count = Math.max(1, Math.ceil((end - start) * SAMPLES));
    const step = (end - start) / count;
    let prev = Infinity, d = at(start);
    for (let i = 0; i <= count && best > 0; i++) {
      const next = i === count ? Infinity : at(start + (i + 1) * step);
      if (d <= prev && d <= next) {
        let lo = start + Math.max(0, i - 1) * step, hi = start + Math.min(count, i + 1) * step;
        for (let j = 0; j < REFINE; j++) {
          const m1 = lo + (hi - lo) / 3, m2 = hi - (hi - lo) / 3;
          if (at(m1) < at(m2)) hi = m2; else lo = m1;
        }
        best = Math.min(best, d, at((lo + hi) / 2));
      }
      prev = d;
      d = next;
    }
  };
  // x'(t) / 3 = h + 2 (dx - 3h) t (1 - t). Split at the two extrema.
  if (dx < h) {
    const turn = (1 - Math.sqrt(1 - 2 * h / (3 * h - dx))) / 2;
    scan(0, turn);
    scan(turn, 1 - turn);
    scan(1 - turn, 1);
  } else scan(0, 1);
  return Math.sqrt(best);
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
    const h = handleLength(p, q);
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
    // Preserve path order for coincident strokes within numerical precision.
    if (dist < bestDist - 0.0001) { bestDist = dist; best = i; }
  }
  return [...list.slice(0, best), point, ...list.slice(best)];
}
