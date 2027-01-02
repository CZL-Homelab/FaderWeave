// SPDX-License-Identifier: AGPL-3.0-only
// Draggable wire knots for the single-layer canvas. Pure geometry, no DOM.
// The curve follows the board spline from canvas-board.mjs: every segment is a
// cubic Bezier with horizontal handles whose length is max(46, |dx| * 0.46).
//
// Render modes are view-only (ComfyUI_frontend f139c90,
// packages/graph-model/src/globalEnums.ts:56-64): 'spline' is SPLINE_LINK
// (the default above), 'straight' is STRAIGHT_LINK (a single straight
// segment through the points) and 'linear' is LINEAR_LINK (an orthogonal
// box route per segment: horizontal, vertical at the segment midpoint,
// horizontal). Studio anchors carry no port direction, so no port outjut
// is added: an outjut direction is undefined for interior knots and for
// reversed spans. Upstream pathRenderer.ts at the same commit draws its
// straightPoints orthogonally and its linearPoints diagonally, inverted
// against the enum comments; this follows the enum comments and the
// classic definitions, not those two point builders. Hit-testing uses
// the same rendered geometry as the path, per mode.

// A wire may hold at most this many points: both endpoints plus the knots.
export const MAX_POINTS = 8;

const isPoint = p => p !== null && typeof p === 'object'
  && Number.isFinite(p.x) && Number.isFinite(p.y);
const requirePoint = (p, name) => {
  if (!isPoint(p)) throw new TypeError(name + ' must be a finite {x,y} point');
};

const handleLength = (p, q) => Math.max(46, Math.abs(q.x - p.x) * 0.46);

// Only the three named modes exist; anything else (including a missing
// value) is the spline, so existing callers keep their exact output.
const renderModeOf = mode => mode === 'straight' || mode === 'linear' ? mode : 'spline';

// The one legal knot list every geometry consumer sees: non-finite
// entries dropped, capped at MAX_POINTS - 2, order and object identity
// (including a shared `p.shared` anchor id) preserved. An already legal
// array is returned by reference so capture/undo identity comparisons
// in canvas-wires keep working; an illegal or over-cap list gets a new
// filtered/capped array. wirePath, wireSegment and insertKnot all go
// through this so picking indexes the same points the path draws;
// canvas-wires points() uses it too so knot handles are built for
// exactly the rendered points. A non-array input is an empty list
// rather than a throw.
export function normalizeKnots(knots) {
  if (!Array.isArray(knots)) return [];
  if (knots.length <= MAX_POINTS - 2 && knots.every(isPoint)) return knots;
  return knots.filter(isPoint).slice(0, MAX_POINTS - 2);
}

// The rendered polyline points of one segment, endpoints included.
// 'straight' is the segment itself; 'linear' turns once at the midpoint
// x, so every leg is axis-aligned and the segment still passes exactly
// through both of its endpoints (a knot included).
function segmentPoints(p, q, mode) {
  if (mode === 'linear') {
    const mid = (p.x + q.x) / 2;
    return [p, { x: mid, y: p.y }, { x: mid, y: q.y }, q];
  }
  return [p, q];
}

// Full rendered polyline for straight/linear, with consecutive duplicate
// points collapsed so degenerate legs (equal x or y) emit no zero-length
// segment. Each segment after the first contributes its points after
// its shared endpoint.
function polylinePoints(pts, mode) {
  const out = [pts[0]];
  for (let i = 0; i < pts.length - 1; i++) {
    for (const pt of segmentPoints(pts[i], pts[i + 1], mode).slice(1)) {
      const last = out[out.length - 1];
      if (!last || last.x !== pt.x || last.y !== pt.y) out.push(pt);
    }
  }
  return out;
}

// Only insertion and branching need this search. A reversed span can pass the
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

// Distance from pt to one rendered segment: the drawn cubic for
// 'spline', the drawn polyline for 'straight'/'linear', so picking
// always agrees with the path wirePath paints for the same mode.
function segmentDistance(p, q, pt, mode) {
  if (mode === 'spline') return curveDistance(p, q, pt);
  let best = Infinity;
  const line = segmentPoints(p, q, mode);
  for (let i = 0; i < line.length - 1; i++) {
    const ax = line[i].x, ay = line[i].y, dx = line[i + 1].x - ax, dy = line[i + 1].y - ay;
    const len2 = dx * dx + dy * dy;
    const t = len2 === 0 ? 0 : Math.max(0, Math.min(1, ((pt.x - ax) * dx + (pt.y - ay) * dy) / len2));
    best = Math.min(best, Math.hypot(pt.x - (ax + t * dx), pt.y - (ay + t * dy)));
  }
  return best;
}

// Build the path d through a→knots→b. Default mode 'spline' keeps the
// board spline rule per segment, byte-identical to before; 'straight'
// and 'linear' render the same point list as straight segments, or as
// orthogonal box routes per segment, respectively. Non-finite knots are
// skipped; the point count is capped at MAX_POINTS.
export function wirePath(a, b, knots = [], mode = 'spline') {
  requirePoint(a, 'wirePath start');
  requirePoint(b, 'wirePath end');
  const pts = [a, ...normalizeKnots(knots), b];
  const renderMode = renderModeOf(mode);
  if (renderMode === 'spline') {
    let d = 'M' + pts[0].x + ',' + pts[0].y;
    for (let i = 0; i < pts.length - 1; i++) {
      const p = pts[i], q = pts[i + 1];
      const h = handleLength(p, q);
      d += ' C' + (p.x + h) + ',' + p.y + ' ' + (q.x - h) + ',' + q.y + ' ' + q.x + ',' + q.y;
    }
    return d;
  }
  const poly = polylinePoints(pts, renderMode);
  let d = 'M' + poly[0].x + ',' + poly[0].y;
  for (let i = 1; i < poly.length; i++) d += ' L' + poly[i].x + ',' + poly[i].y;
  return d;
}

// Segment i has i bends upstream. Like the stroke hit test in ComfyUI
// f139c90, resolve folds on the drawn curve and prefer the first tied span.
// Shift-drag needs the same interval as Alt-click even on a full cable.
export function wireSegment(a, b, knots, point, mode = 'spline') {
  const poly = [a, ...normalizeKnots(knots), b];
  const renderMode = renderModeOf(mode);
  let best = 0, bestDist = Infinity;
  for (let i = 0; i < poly.length - 1; i++) {
    const dist = segmentDistance(poly[i], poly[i + 1], point, renderMode);
    // Preserve path order for coincident strokes within numerical precision.
    if (dist < bestDist - 0.0001) { bestDist = dist; best = i; }
  }
  return best;
}

export function insertKnot(a, b, knots, point, mode = 'spline') {
  requirePoint(a, 'insertKnot start');
  requirePoint(b, 'insertKnot end');
  // Copy even a legal normalized array: insertKnot always returns a
  // fresh list and never mutates the caller's knots.
  const list = normalizeKnots(knots).slice();
  if (!isPoint(point) || list.length >= MAX_POINTS - 2) return list;
  list.splice(wireSegment(a, b, list, point, mode), 0, point);
  return list;
}
