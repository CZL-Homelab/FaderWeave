// SPDX-License-Identifier: AGPL-3.0-only
// Smart alignment guides for the single audio canvas.
// 单层音频画布的智能对齐参考线。纯函数，无依赖，无副作用。

const THRESHOLD_PX = 6;
const EPS = 1e-9;

const finite = value => typeof value === 'number' && Number.isFinite(value);

// Normalise a candidate box; returns null when any field is unusable.
// 整理候选盒；任一字段不可用时返回 null。
function box(value) {
  if (!value || typeof value !== 'object') return null;
  const { x, y, w, h } = value;
  if (![x, y, w, h].every(finite)) return null;
  return { x, y, w: Math.abs(w), h: Math.abs(h) };
}

// Find the closest alignment on one axis within the screen-pixel tolerance.
// 在指定轴上寻找容差内最近的对齐；距离并列时保留先出现的候选。
function snapAxis(rect, boxes, axis, sizeKey, tolerance) {
  const start = rect[axis];
  const size = rect[sizeKey];
  const moveEdges = [start, start + size];
  const moveCenter = start + size / 2;
  let best = null;
  for (const target of boxes) {
    const targetStart = target[axis];
    const targetSize = target[sizeKey];
    const targetEdges = [targetStart, targetStart + targetSize];
    const targetCenter = targetStart + targetSize / 2;
    // Corresponding edges first, then cross edges, then centers.
    // 先同名边缘，再交叉边缘，最后中心对中心。
    const pairs = [
      [moveEdges[0], targetEdges[0]],
      [moveEdges[1], targetEdges[1]],
      [moveEdges[0], targetEdges[1]],
      [moveEdges[1], targetEdges[0]],
      [moveCenter, targetCenter]
    ];
    for (const [moving, fixed] of pairs) {
      const delta = fixed - moving;
      const distance = Math.abs(delta);
      if (distance > tolerance + EPS) continue;
      // Stable preference: nearest wins; ties keep the earlier pair/target.
      // 稳定优先：更近者胜；平局保留更早的配对或目标。
      if (!best || distance < best.distance - EPS) {
        best = { delta, distance, at: fixed, target };
      }
    }
  }
  return best;
}

export function smartSnap(rect, targets, scale) {
  const moving = box(rect);
  if (!moving) return { dx: 0, dy: 0, guides: [] };
  const zoom = finite(scale) && scale > 0 ? scale : 1;
  const tolerance = THRESHOLD_PX / zoom;
  const list = Array.isArray(targets) ? targets.map(box).filter(Boolean) : [];
  if (!list.length) return { dx: 0, dy: 0, guides: [] };

  const x = snapAxis(moving, list, 'x', 'w', tolerance);
  const y = snapAxis(moving, list, 'y', 'h', tolerance);
  const dx = x ? x.delta : 0;
  const dy = y ? y.delta : 0;
  const moved = {
    x: moving.x + dx,
    y: moving.y + dy,
    w: moving.w,
    h: moving.h
  };

  const guides = [];
  if (x) {
    // Vertical line spans both boxes on the y axis. 竖线覆盖两对象的纵向范围。
    const target = x.target;
    guides.push({
      axis: 'x',
      at: x.at,
      from: Math.min(moved.y, target.y),
      to: Math.max(moved.y + moved.h, target.y + target.h)
    });
  }
  if (y) {
    // Horizontal line spans both boxes on the x axis. 横线覆盖两对象的横向范围。
    const target = y.target;
    guides.push({
      axis: 'y',
      at: y.at,
      from: Math.min(moved.x, target.x),
      to: Math.max(moved.x + moved.w, target.x + target.w)
    });
  }
  return { dx, dy, guides };
}
