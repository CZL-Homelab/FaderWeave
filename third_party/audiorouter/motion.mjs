// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Patrick Desjardins.
// https://github.com/MrDesjardins/audiorouter/blob/99a09a74e0ea999c924f3bdf6e5b5d71c09d1410/ui/src/flowLine.tsx
// Modified 2026-12-27 by FaderWeave contributors. Kept the path and motion math, removed React and types.
// See ../../LICENSES/GPL-3.0-only.txt and ../../THIRD_PARTY_NOTICES.md.

/** Approximate a cubic bezier path length from its "M x,y C ..." string. */
export function bezierLength(path) {
  const numbers = path.match(/-?\d+(?:\.\d+)?(?:e-?\d+)?/gi)?.map(Number) ?? [];
  if (numbers.length < 8)
    return Math.max(1, Math.hypot((numbers[2] ?? 0) - (numbers[0] ?? 0), (numbers[3] ?? 0) - (numbers[1] ?? 0)));
  const [x0, y0, x1, y1, x2, y2, x3, y3] = numbers;
  let length = 0,
    px = x0,
    py = y0;
  for (let step = 1; step <= 24; step += 1) {
    const t = step / 24,
      u = 1 - t;
    const x = u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3;
    const y = u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3;
    length += Math.hypot(x - px, y - py);
    px = x;
    py = y;
  }
  return length;
}

/** Points of an "M x,y C ..." path (or a straight "M x,y L x,y"), dense in t. */
function pathPoints(path, count) {
  const n = path.match(/-?\d+(?:\.\d+)?(?:e-?\d+)?/gi)?.map(Number) ?? [];
  const [x0 = 0, y0 = 0] = n;
  if (n.length < 8) {
    const [x1 = x0, y1 = y0] = n.slice(2);
    return Array.from({ length: count + 1 }, (_, i) => ({
      x: x0 + ((x1 - x0) * i) / count,
      y: y0 + ((y1 - y0) * i) / count,
    }));
  }
  const [, , x1, y1, x2, y2, x3, y3] = n;
  return Array.from({ length: count + 1 }, (_, i) => {
    const t = i / count,
      u = 1 - t;
    return {
      x: u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3,
      y: u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3,
    };
  });
}

/**
 * Transform keyframes that carry a comet along `path` at constant speed,
 * turned along the curve. Angles are unwrapped so a curve through ±180°
 * never spins the comet.
 */
export function cometKeyframes(path, samples = 32) {
  const dense = pathPoints(path, 96);
  const lengths = [0];
  for (let i = 1; i < dense.length; i += 1)
    lengths.push(lengths[i - 1] + Math.hypot(dense[i].x - dense[i - 1].x, dense[i].y - dense[i - 1].y));
  const total = Math.max(lengths.at(-1), 1e-6);
  const at = (distance) => {
    let i = 1;
    while (i < lengths.length - 1 && lengths[i] < distance) i += 1;
    const span = lengths[i] - lengths[i - 1] || 1;
    const f = Math.min(1, Math.max(0, (distance - lengths[i - 1]) / span));
    return {
      x: dense[i - 1].x + (dense[i].x - dense[i - 1].x) * f,
      y: dense[i - 1].y + (dense[i].y - dense[i - 1].y) * f,
    };
  };
  const frames = [];
  let previousAngle = null;
  for (let k = 0; k <= samples; k += 1) {
    const s = (k / samples) * total;
    const point = at(s);
    const ahead = at(Math.min(total, s + total / samples / 2));
    const behind = at(Math.max(0, s - total / samples / 2));
    let angle = (Math.atan2(ahead.y - behind.y, ahead.x - behind.x) * 180) / Math.PI;
    if (previousAngle !== null) angle = previousAngle + ((((angle - previousAngle) % 360) + 540) % 360) - 180;
    previousAngle = angle;
    frames.push({
      offset: k / samples,
      transform: `translate(${point.x.toFixed(1)}px, ${point.y.toFixed(1)}px) rotate(${angle.toFixed(1)}deg)`,
    });
  }
  return frames;
}
