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

// A zero-length segment is a single point.
function segmentDistance(p, q, pt) {
  const dx = q.x - p.x, dy = q.y - p.y;
  const len = dx * dx + dy * dy;
  let t = len ? ((pt.x - p.x) * dx + (pt.y - p.y) * dy) / len : 0;
  t = Math.min(1, Math.max(0, t));
  return Math.hypot(pt.x - (p.x + t * dx), pt.y - (p.y + t * dy));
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

// Insert point into the knot list on the polyline segment closest to it.
// The polyline is a→knots→b, so segment i of it starts at knot index i; the
// new point lands right after that segment's start. Ties keep the earliest
// segment. Non-finite points and an already full list are ignored, and the
// input array is never mutated: a fresh list is always returned.
export function insertKnot(a, b, knots, point) {
  requirePoint(a, 'insertKnot start');
  requirePoint(b, 'insertKnot end');
  const list = Array.isArray(knots) ? knots.filter(isPoint).slice(0, MAX_POINTS - 2) : [];
  if (!isPoint(point) || list.length >= MAX_POINTS - 2) return list.slice();
  const poly = [a, ...list, b];
  let best = 0, bestDist = Infinity;
  for (let i = 0; i < poly.length - 1; i++) {
    const dist = segmentDistance(poly[i], poly[i + 1], point);
    if (dist < bestDist) { bestDist = dist; best = i; }
  }
  return [...list.slice(0, best), point, ...list.slice(best)];
}
